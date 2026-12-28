//! Text of an English pack applied inside the mapped `ago.exe` (contract: `src/runtime/language_pack.h`).

/// Entry of another file than ago.exe: kept, never applied.
const OTHER_FILE: u32 = u32::MAX;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Entry {
    pub file_offset: u32,
    pub original: Vec<u8>,
    pub translated: Vec<u8>,
}

/// `fgo_lang_apply_stats`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ApplyStats {
    pub applied: u32,
    pub unchanged: u32,
    pub mismatched: u32,
    pub too_long: u32,
    pub outside: u32,
    pub other_file: u32,
}

/// An array of flat objects with string values. Bytes that are not UTF-8 pass through, as the game's text may hold them.
struct Reader<'a>(&'a [u8]);
impl Reader<'_> {
    fn skip(&mut self) {
        while let [b' ' | b'\t' | b'\r' | b'\n', rest @ ..] = self.0 {
            self.0 = rest;
        }
    }
    fn expect(&mut self, c: u8) -> bool {
        self.skip();
        match self.0 {
            [first, rest @ ..] if *first == c => {
                self.0 = rest;
                true
            }
            _ => false,
        }
    }
    fn byte(&mut self) -> Option<u8> {
        let (first, rest) = self.0.split_first()?;
        self.0 = rest;
        Some(*first)
    }
    fn hex4(&mut self) -> Option<u32> {
        (0..4).try_fold(0, |v, _| Some(v << 4 | (self.byte()? as char).to_digit(16)?))
    }
    fn string(&mut self) -> Option<Vec<u8>> {
        if !self.expect(b'"') {
            return None;
        }
        let mut out = Vec::new();
        loop {
            let c = match self.byte()? {
                b'"' => return Some(out),
                0..0x20 => return None,
                b'\\' => self.escape()?,
                plain => {
                    out.push(plain);
                    continue;
                }
            };
            out.extend_from_slice(c.encode_utf8(&mut [0; 4]).as_bytes());
        }
    }
    fn escape(&mut self) -> Option<char> {
        Some(match self.byte()? {
            c @ (b'"' | b'\\' | b'/') => c as char,
            b'b' => '\x08',
            b'f' => '\x0c',
            b'n' => '\n',
            b'r' => '\r',
            b't' => '\t',
            b'u' => match self.hex4()? {
                high @ 0xd800..0xdc00 => {
                    if self.byte()? != b'\\' || self.byte()? != b'u' {
                        return None;
                    }
                    let low = self.hex4().filter(|l| (0xdc00..0xe000).contains(l))?;
                    char::from_u32(0x10000 + ((high - 0xd800) << 10) + (low - 0xdc00))?
                }
                c => char::from_u32(c)?, /* None for a lone low surrogate */
            },
            _ => return None,
        })
    }
    fn entry(&mut self) -> Option<Entry> {
        if !self.expect(b'{') {
            return None;
        }
        let (mut id, mut original, mut translated) = (None, None, None);
        loop {
            let key = self.string()?;
            if !self.expect(b':') {
                return None;
            }
            let value = self.string()?;
            if key == b"id" {
                id = Some(value);
            } else if key == "原文".as_bytes() {
                original = Some(value);
            } else if key == "译文".as_bytes() {
                translated = Some(value);
            }
            if self.expect(b',') {
                continue;
            }
            return if self.expect(b'}') { Some(Entry { file_offset: offset_of(&id?)?, original: original?, translated: translated? }) } else { None };
        }
    }
}

/// "ago.exe||<decimal file offset>". Digits only (the C version also took a sign or spaces, which no pack has).
fn offset_of(id: &[u8]) -> Option<u32> {
    let id = id.split(|b| *b == 0).next()?;
    let bar = id.windows(2).position(|w| w == b"||")?;
    let (file, number) = (&id[..bar], &id[bar + 2..]);
    if file != b"ago.exe" {
        return Some(OTHER_FILE);
    }
    if number.is_empty() || !number.iter().all(u8::is_ascii_digit) {
        return None;
    }
    std::str::from_utf8(number).ok()?.parse().ok().filter(|v| *v != OTHER_FILE)
}

/// None on malformed input.
pub fn parse(json: &[u8]) -> Option<Vec<Entry>> {
    let mut r = Reader(json.strip_prefix(b"\xef\xbb\xbf").unwrap_or(json));
    let mut entries = Vec::new();
    if !r.expect(b'[') {
        return None;
    }
    if !r.expect(b']') {
        loop {
            entries.push(r.entry()?);
            if r.expect(b',') {
                continue;
            }
            if r.expect(b']') {
                break;
            }
            return None;
        }
    }
    r.skip();
    r.0.is_empty().then_some(entries)
}

/// Where `length` bytes at a file offset are in the mapped image, through the image's own section table.
fn image_offset(image: &[u8], file_offset: u32, length: usize) -> Option<usize> {
    let word = |at: usize| Some(u32::from_le_bytes(image.get(at..at.checked_add(4)?)?.try_into().ok()?) as usize);
    let half = |at: usize| Some(u16::from_le_bytes(image.get(at..at.checked_add(2)?)?.try_into().ok()?) as usize);
    if image.len() < 0x400 {
        return None;
    }
    let header = word(0x3c)?;
    if image.get(header..header.checked_add(24)?)?.get(..4)? != b"PE\0\0" {
        return None;
    }
    let table = header + 24 + half(header + 20)?;
    let sections = half(header + 6)?;
    image.get(table..table.checked_add(sections * 40)?)?;
    let file_offset = file_offset as usize;
    for s in (0..sections).map(|i| table + i * 40) {
        let (vsize, address, rsize, raw) = (word(s + 8)?, word(s + 12)?, word(s + 16)?, word(s + 20)?);
        if file_offset >= raw && file_offset + length <= raw + rsize.min(vsize) {
            let at = address + (file_offset - raw);
            return (at + length <= image.len()).then_some(at);
        }
    }
    None
}

/// One entry as the caller holds it.
#[derive(Clone, Copy)]
pub struct Text<'a> {
    pub file_offset: u32,
    pub original: &'a [u8],
    pub translated: &'a [u8],
}
impl<'a> From<&'a Entry> for Text<'a> {
    fn from(e: &'a Entry) -> Self {
        Self { file_offset: e.file_offset, original: &e.original, translated: &e.translated }
    }
}
impl Text<'_> {
    /// The image offset of the original text, whose NUL is inside the image too.
    fn place(&self, image: &[u8]) -> Option<usize> {
        if self.original.is_empty() { None } else { image_offset(image, self.file_offset, self.original.len() + 1) }
    }
}

pub fn apply<'a>(texts: impl Iterator<Item = Text<'a>>, image: &mut [u8]) -> ApplyStats {
    let mut stats = ApplyStats::default();
    for e in texts {
        let count = if e.file_offset == OTHER_FILE {
            &mut stats.other_file
        } else if let Some(at) = e.place(image) {
            let size = e.original.len();
            let there = &mut image[at..=at + size];
            if there[..size] != *e.original || there[size] != 0 {
                &mut stats.mismatched
            } else if e.translated.len() > size || e.translated.contains(&0) {
                &mut stats.too_long
            } else if e.translated.is_empty() || e.translated == e.original {
                /* Empty means "no translation": the original stays. Emptying the kana tables of the name entry, which
                   the English pack leaves empty, stops the game at start. */
                &mut stats.unchanged
            } else {
                there[..e.translated.len()].copy_from_slice(e.translated);
                there[e.translated.len()..].fill(0);
                &mut stats.applied
            }
        } else {
            &mut stats.outside
        };
        *count += 1;
    }
    stats
}

/// The image range `apply` would write.
pub fn span<'a>(texts: impl Iterator<Item = Text<'a>>, image: &[u8]) -> Option<(usize, usize)> {
    texts
        .filter(|e| e.file_offset != OTHER_FILE)
        .filter_map(|e| e.place(image).map(|at| (at, at + e.original.len() + 1)))
        .reduce(|a, b| (a.0.min(b.0), a.1.max(b.1)))
}

/// The C interface of `language_pack.h`.
mod ffi {
    use super::*;
    use crate::Status;
    use std::{
        ffi::c_char,
        ptr::{null_mut, slice_from_raw_parts_mut},
        slice,
    };

    #[repr(C)]
    pub struct LangString {
        file_offset: u32,
        original_bytes: u32,
        translated_bytes: u32,
        original: *const c_char,
        translated: *const c_char,
    }
    /// `storage` is this module's own `Box<Vec<Entry>>`; the item texts point into it and end with a NUL. A caller may
    /// reorder `items` and lower `count` (the runner's FGO_LANGUAGE_EXE_RANGE does): `capacity` keeps the real length.
    #[repr(C)]
    pub struct LangStrings {
        count: u32,
        capacity: u32,
        items: *mut LangString,
        storage: *mut Vec<Entry>,
    }
    const EMPTY: LangStrings = LangStrings { count: 0, capacity: 0, items: null_mut(), storage: null_mut() };

    /// # Safety
    /// `s` is null or was filled by `fgo_lang_strings_parse` and not freed since.
    unsafe fn texts<'a>(s: *const LangStrings) -> Option<impl Iterator<Item = Text<'a>>> {
        // SAFETY: the caller's promise; every item is one parse made, so its texts live as long as `storage`.
        unsafe {
            let s = s.as_ref()?;
            let items: &'a [LangString] = if s.items.is_null() { &[] } else { slice::from_raw_parts(s.items, s.count as usize) };
            Some(items.iter().map(|i| Text {
                file_offset: i.file_offset,
                original: slice::from_raw_parts(i.original.cast(), i.original_bytes as usize),
                translated: slice::from_raw_parts(i.translated.cast(), i.translated_bytes as usize),
            }))
        }
    }

    /// # Safety
    /// `json` points at `bytes` readable bytes and `out` at a writable `fgo_lang_strings`, or they are null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_lang_strings_parse(json: *const u8, bytes: usize, out: *mut LangStrings) -> Status {
        if json.is_null() || out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: both pointers are valid as promised.
        let json = unsafe {
            out.write(EMPTY);
            slice::from_raw_parts(json, bytes)
        };
        let Some(mut list) = parse(json) else { return Status::Invalid };
        let items: Box<[LangString]> = list
            .iter_mut()
            .map(|e| {
                let sizes = (e.original.len() as u32, e.translated.len() as u32);
                /* a NUL after each text for C readers, outside the vector's length */
                for text in [&mut e.original, &mut e.translated] {
                    text.push(0);
                    text.pop();
                }
                LangString { file_offset: e.file_offset, original_bytes: sizes.0, translated_bytes: sizes.1, original: e.original.as_ptr().cast(), translated: e.translated.as_ptr().cast() }
            })
            .collect();
        let count = items.len() as u32;
        // SAFETY: `out` is valid as promised.
        unsafe { out.write(LangStrings { count, capacity: count, items: Box::into_raw(items).cast(), storage: Box::into_raw(Box::new(list)) }) };
        Status::Ok
    }

    /// # Safety
    /// As `texts`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_lang_strings_free(s: *mut LangStrings) {
        // SAFETY: the pointers are null or come from the matching into_raw calls in parse.
        unsafe {
            if s.is_null() {
                return;
            }
            let old = s.replace(EMPTY);
            if !old.items.is_null() {
                drop(Box::from_raw(slice_from_raw_parts_mut(old.items, old.capacity as usize)));
            }
            if !old.storage.is_null() {
                drop(Box::from_raw(old.storage));
            }
        }
    }

    /// # Safety
    /// As `texts`; `image` points at `bytes` writable bytes nobody else uses during the call, `stats` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_lang_strings_apply(s: *const LangStrings, image: *mut u8, bytes: u64, stats: *mut ApplyStats) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(list) = texts(s) else { return Status::Invalid };
            if image.is_null() || stats.is_null() {
                return Status::Invalid;
            }
            stats.write(apply(list, slice::from_raw_parts_mut(image, bytes as usize)));
        }
        Status::Ok
    }

    /// # Safety
    /// As `texts`; `image` points at `bytes` readable bytes or is null; `first` and `end` are writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_lang_strings_span(s: *const LangStrings, image: *const u8, bytes: u64, first: *mut u64, end: *mut u64) {
        // SAFETY: the caller's promise.
        unsafe {
            let found = texts(s).filter(|_| !image.is_null()).and_then(|list| span(list, slice::from_raw_parts(image, bytes as usize)));
            let (a, b) = found.unwrap_or((0, 0));
            first.write(a as u64);
            end.write(b as u64);
        }
    }
}
