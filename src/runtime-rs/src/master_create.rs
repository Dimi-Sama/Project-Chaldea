//! The Master name as the player edits it and the on-screen keyboard (contract and the original's rules:
//! `src/runtime/frontend/master_create.h`).
use std::{ffi::CStr, sync::LazyLock};

pub const NAME_CHARS: usize = 12;
/// A full name in UTF-8 with its NUL: every accepted character takes at most three bytes.
pub const NAME_BYTES: usize = NAME_CHARS * 3 + 1;
const IDEOGRAPHIC_SPACE: u32 = 0x3000;

/// `fgo_name_problem`; the last three are the game's own answers.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(u32)]
pub enum Problem {
    Empty = 1,
    Blank,
    Character,
    GameWord,
    GameCharacter,
    GameBlank,
}
const UNKNOWN: &CStr = c"The name cannot be used.";
impl Problem {
    /// Of the header's number, which is not FGO_NAME_OK.
    pub fn from_raw(raw: u32) -> Option<Self> {
        use Problem::*;
        let known = [Empty, Blank, Character, GameWord, GameCharacter, GameBlank];
        known.into_iter().find(|&p| p as u32 == raw)
    }
    fn c_text(self) -> &'static CStr {
        match self {
            Self::Empty => c"Enter a name for your Master.",
            Self::Blank | Self::GameBlank => c"The name cannot be only spaces.",
            Self::Character => c"The name contains a character that cannot be used: kana, letters, digits and common symbols only.",
            Self::GameWord => c"The game does not allow this name: it contains a word on the game's list of refused words.",
            Self::GameCharacter => c"The game does not allow a character of this name.",
        }
    }
    pub fn text(self) -> &'static str {
        self.c_text().to_str().unwrap_or_default()
    }
}
/// Printable ASCII, Latin-1 letters, kana with their marks, and the full-width forms of ASCII.
fn allowed(cp: u32) -> bool {
    matches!(cp, 0x20..=0x7e | 0xc0..=0xd6 | 0xd8..=0xf6 | 0xf8..=0xff | IDEOGRAPHIC_SPACE | 0x3041..=0x3096 | 0x30a1..=0x30fc | 0xff01..=0xff5e)
}
/// Why a character did not go in.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Refused {
    Full,
    Character,
}

/// `fgo_name_field`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Name {
    cp: [u32; NAME_CHARS],
    len: u32,
    cursor: u32,
}
impl Name {
    fn end(&self) -> usize {
        (self.len as usize).min(NAME_CHARS)
    }
    fn at(&self) -> usize {
        (self.cursor as usize).min(self.end())
    }
    pub fn count(&self) -> usize {
        self.end()
    }
    pub fn cursor(&self) -> usize {
        self.at()
    }
    /// At the cursor.
    pub fn insert(&mut self, cp: u32) -> Result<(), Refused> {
        if !allowed(cp) {
            return Err(Refused::Character);
        }
        let (at, end) = (self.at(), self.end());
        if end == NAME_CHARS {
            return Err(Refused::Full);
        }
        self.cp.copy_within(at..end, at + 1);
        self.cp[at] = cp;
        (self.len, self.cursor) = (end as u32 + 1, at as u32 + 1);
        Ok(())
    }
    pub fn insert_space(&mut self) -> Result<(), Refused> {
        self.insert(IDEOGRAPHIC_SPACE)
    }
    /// The accepted characters of a text, while there is room: how many went in and the first one refused.
    pub fn insert_text(&mut self, text: &str) -> (u32, Option<char>) {
        let (mut inserted, mut refused) = (0, None);
        for c in text.chars() {
            match self.insert(c.into()) {
                Ok(()) => inserted += 1,
                Err(Refused::Character) => refused = refused.or(Some(c)),
                Err(Refused::Full) => break,
            }
        }
        (inserted, refused)
    }
    fn remove(&mut self, at: usize) {
        let end = self.end();
        self.cp.copy_within(at + 1..end, at);
        (self.len, self.cursor) = (end as u32 - 1, at as u32);
    }
    pub fn backspace(&mut self) {
        if self.at() > 0 {
            self.remove(self.at() - 1);
        }
    }
    pub fn delete(&mut self) {
        if self.at() < self.end() {
            self.remove(self.at());
        }
    }
    pub fn step(&mut self, by: i32) {
        self.cursor = (i64::from(self.cursor) + i64::from(by)).clamp(0, self.len.into()) as u32;
    }
    pub fn home(&mut self) {
        self.cursor = 0;
    }
    pub fn to_end(&mut self) {
        self.cursor = self.len;
    }
    fn prefix(&self, chars: usize) -> String {
        self.cp[..self.end().min(chars)].iter().filter_map(|&cp| char::from_u32(cp)).collect()
    }
    pub fn text(&self) -> String {
        self.prefix(NAME_CHARS)
    }
    /// What stands before the cursor.
    pub fn before_cursor(&self) -> String {
        self.prefix(self.at())
    }
    /// These rules only, not the game's; with the character that is refused.
    pub fn check(&self) -> Result<(), (Problem, Option<char>)> {
        let name = &self.cp[..self.end()];
        if name.is_empty() {
            return Err((Problem::Empty, None));
        }
        if let Some(&bad) = name.iter().find(|&&cp| !allowed(cp)) {
            return Err((Problem::Character, char::from_u32(bad)));
        }
        if name.iter().all(|&cp| matches!(cp, 0x20 | IDEOGRAPHIC_SPACE)) { Err((Problem::Blank, None)) } else { Ok(()) }
    }
}

/* ---- the on-screen keyboard ---- */

pub const COLUMNS: usize = 10;
/// Of the largest page.
pub const MAX_ROWS: usize = 9;
pub const PAGES: usize = 4;
/* the player's own letters first; Japanese after them */
const ACCENTED: usize = 1;
const HIRAGANA: usize = 2;
const KATAKANA: usize = 3;
pub const PAGE_NAMES: [&CStr; PAGES] = [c"ABC abc", c"\u{c0} \u{e9} \u{f1}", c"\u{3042} Hiragana", c"\u{30a2} Katakana"];
/* "_" is an empty cell; the katakana page is the hiragana one shifted by 0x60 */
#[rustfmt::skip]
const KANA: &[&str] = &["あいうえおかきくけこ", "さしすせそたちつてと", "なにぬねのはひふへほ", "まみむめもやゆよわを", "らりるれろんー・__",
    "がぎぐげござじずぜぞ", "だぢづでどばびぶべぼ", "ぱぴぷぺぽぁぃぅぇぉ", "っゃゅょゎゔ____"];
const LATIN: &[&str] = &["ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ.-'&", "abcdefghij", "klmnopqrst", "uvwxyz!?,_", "1234567890"];
const ACCENTS: &[&str] = &["ÀÁÂÄÃÅÆÇÈÉ", "ÊËÌÍÎÏÑÒÓÔ", "ÖÕØÙÚÛÜÝ__", "àáâäãåæçèé", "êëìíîïñòóô", "öõøùúûüýÿß"];

type Page = Vec<[Option<char>; COLUMNS]>;
static CELLS: LazyLock<[Page; PAGES]> = LazyLock::new(|| {
    std::array::from_fn(|page| {
        let rows = match page {
            HIRAGANA | KATAKANA => KANA,
            ACCENTED => ACCENTS,
            _ => LATIN,
        };
        let cell = |c: char| match c {
            '_' => None,
            'ぁ'..='ゖ' if page == KATAKANA => char::from_u32(u32::from(c) + 0x60),
            _ => Some(c),
        };
        let row = |text: &&str| {
            let mut cells = text.chars().map(cell);
            std::array::from_fn(|_| cells.next().flatten())
        };
        rows.iter().map(row).collect()
    })
});
pub fn page_name(page: usize) -> &'static str {
    PAGE_NAMES.get(page).and_then(|n| n.to_str().ok()).unwrap_or_default()
}
pub fn rows(page: usize) -> usize {
    CELLS.get(page).map_or(0, Vec::len)
}
/// None: an empty cell, or none at all.
pub fn cell(page: usize, row: usize, column: usize) -> Option<char> {
    *CELLS.get(page)?.get(row)?.get(column)?
}

mod ffi {
    use super::*;
    use std::{
        ffi::{c_char, c_int},
        slice,
    };

    /// # Safety
    /// Every function here: pointers are null or valid for what the header says.
    unsafe fn edit(n: *mut Name, change: impl FnOnce(&mut Name)) {
        // SAFETY: the caller's promise.
        if let Some(n) = unsafe { n.as_mut() } {
            change(n);
        }
    }
    unsafe fn put(text: &str, out: *mut u8, room: usize) -> usize {
        if out.is_null() || room == 0 {
            return 0;
        }
        /* whole characters only */
        let end = (0..=text.len().min(room - 1)).rev().find(|&i| text.is_char_boundary(i)).unwrap_or(0);
        // SAFETY: the same promise: `out` holds `room` bytes.
        unsafe { crate::blob::put_text(slice::from_raw_parts_mut(out, room), &text.as_bytes()[..end]) };
        end
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_name_char_allowed(cp: u32) -> c_int {
        allowed(cp).into()
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_clear(n: *mut Name) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, |n| *n = Name::default()) };
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_insert(n: *mut Name, cp: u32) -> c_int {
        // SAFETY: the caller's promise.
        match unsafe { n.as_mut() }.map(|n| n.insert(cp)) {
            Some(Ok(())) => 1,
            Some(Err(Refused::Full)) => 0,
            _ => -1,
        }
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_insert_utf8(n: *mut Name, text: *const c_char, refused: *mut u32) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let (inserted, bad) = match n.as_mut() {
                Some(n) if !text.is_null() => n.insert_text(&CStr::from_ptr(text).to_string_lossy()),
                _ => (0, None),
            };
            if !refused.is_null() {
                refused.write(bad.map_or(0, u32::from));
            }
            inserted
        }
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_backspace(n: *mut Name) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, Name::backspace) };
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_delete(n: *mut Name) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, Name::delete) };
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_move(n: *mut Name, delta: c_int) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, |n| n.step(delta)) };
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_home(n: *mut Name) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, Name::home) };
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_end(n: *mut Name) {
        // SAFETY: the caller's promise.
        unsafe { edit(n, Name::to_end) };
    }
    /// # Safety
    /// See `edit`; `out` is writable for `room` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_utf8(n: *const Name, out: *mut u8, room: usize) -> usize {
        // SAFETY: the caller's promise.
        unsafe { put(&n.as_ref().map(Name::text).unwrap_or_default(), out, room) }
    }
    /// # Safety
    /// See `fgo_name_utf8`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_utf8_prefix(n: *const Name, chars: u32, out: *mut u8, room: usize) -> usize {
        // SAFETY: the caller's promise.
        unsafe { put(&n.as_ref().map(|n| n.prefix(chars as usize)).unwrap_or_default(), out, room) }
    }
    /// # Safety
    /// See `edit`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_name_check(n: *const Name, bad_cp: *mut u32) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let result = n.as_ref().map_or(Err((Problem::Empty, None)), Name::check);
            if !bad_cp.is_null() {
                bad_cp.write(result.err().and_then(|(_, bad)| bad).map_or(0, u32::from));
            }
            result.err().map_or(0, |(problem, _)| problem as u32)
        }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_name_problem_text(p: u32) -> *const c_char {
        if p == 0 { c"" } else { Problem::from_raw(p).map_or(UNKNOWN, Problem::c_text) }.as_ptr()
    }
    fn index(n: c_int) -> usize {
        usize::try_from(n).unwrap_or(usize::MAX)
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_osk_page_name(page: c_int) -> *const c_char {
        PAGE_NAMES.get(index(page)).copied().unwrap_or_default().as_ptr()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_osk_rows(page: c_int) -> c_int {
        rows(index(page)) as c_int
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_osk_cell(page: c_int, row: c_int, column: c_int) -> u32 {
        cell(index(page), index(row), index(column)).map_or(0, u32::from)
    }
    /// # Safety
    /// `out` is writable for four bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_utf8_put(cp: u32, out: *mut u8) -> usize {
        // SAFETY: the caller's promise; only the character's own bytes are written.
        char::from_u32(cp).map_or(0, |c| c.encode_utf8(unsafe { slice::from_raw_parts_mut(out, c.len_utf8()) }).len())
    }
}
