//! Characters, strings, and numbers in strings; the "C" locale.
use super::*;
use error::*;
use std::ffi::c_int;

pub const UPPER: u32 = 0x1;
pub const LOWER: u32 = 0x2;
pub const DIGIT: u32 = 0x4;
pub const SPACE: u32 = 0x8;
pub const PUNCTUATION: u32 = 0x10;
pub const CONTROL: u32 = 0x20;
pub const BLANK: u32 = 0x40;
pub const HEXADECIMAL: u32 = 0x80;
pub const LETTER: u32 = 0x103;
/// What a character is in the UCRT's table; what is not ASCII is nothing.
fn class(c: u32) -> u32 {
    match u8::try_from(c).unwrap_or(0xff) {
        9..=13 => CONTROL | SPACE,
        0..=31 | 127 => CONTROL,
        b' ' => SPACE | BLANK,
        b'0'..=b'9' => DIGIT | HEXADECIMAL,
        b'A'..=b'F' => UPPER | HEXADECIMAL,
        b'a'..=b'f' => LOWER | HEXADECIMAL,
        b'G'..=b'Z' => UPPER,
        b'g'..=b'z' => LOWER,
        33..=126 => PUNCTUATION,
        _ => 0,
    }
}
pub fn is_space(c: impl Into<u32>) -> bool {
    class(c.into()) & SPACE != 0
}
macro_rules! classes {
    ($($name:ident $class:expr;)*) => { calls! { $($name(c) { (class(c as u32) & ($class)).into() })* } };
}
classes! {
    isalnum LETTER | DIGIT;
    isalpha LETTER;
    iscntrl CONTROL;
    isdigit DIGIT;
    islower LOWER;
    isprint BLANK | PUNCTUATION | LETTER | DIGIT;
    ispunct PUNCTUATION;
    isspace SPACE;
    isupper UPPER;
    isxdigit HEXADECIMAL;
}

mod host {
    use super::*;
    unsafe extern "C" {
        /* these two for their speed; the numbers because their rounding is right and the same everywhere */
        pub fn strcmp(a: *const c_char, b: *const c_char) -> c_int;
        pub fn strncmp(a: *const c_char, b: *const c_char, count: usize) -> c_int;
        pub fn strtod(text: *const c_char, end: *mut *mut c_char) -> f64;
        pub fn strtof(text: *const c_char, end: *mut *mut c_char) -> f32;
    }
}
/// `strlen`
///
/// # Safety
/// A string.
unsafe fn length(text: u64) -> usize {
    // SAFETY: the caller's promise.
    unsafe { CStr::from_ptr(text as *const c_char) }.count_bytes()
}
/// What Microsoft's `strcmp` leaves in the whole register.
fn sign(v: c_int) -> u64 {
    i64::from(v.signum()) as u64
}
/// The place of the first character that fits, or 0.
///
/// # Safety
/// A string.
unsafe fn first(text: u64, fits: impl Fn(u8) -> bool) -> u64 {
    // SAFETY: the caller's promise.
    unsafe { chars(text as *const u8) }.position(fits).map_or(0, |i| text + i as u64)
}
/// `strrchr`, `wcsrchr`; the 0 counts.
///
/// # Safety
/// A string.
unsafe fn last<C: Char>(text: u64, c: C) -> u64 {
    // SAFETY: the caller's promise.
    let text = unsafe { std::slice::from_raw_parts(text as *const C, whole(text as *const C).len() + 1) };
    text.iter().rposition(|x| *x == c).map_or(0, |i| &raw const text[i] as u64)
}
/// `strstr`, `wcsstr`
///
/// # Safety
/// Two strings.
unsafe fn find<C: Char>(text: u64, what: u64) -> u64 {
    // SAFETY: the caller's promise.
    let what = unsafe { whole(what as *const C) };
    if what.is_empty() {
        return text;
    }
    let mut at = text as *const C;
    // SAFETY: up to the end of the text.
    unsafe {
        while *at != C::from(0) {
            if chars(at).take(what.len()).eq(what.iter().copied()) {
                return at as u64;
            }
            at = at.add(1);
        }
    }
    0
}
/// `strncpy_s`, `wcsncpy_s`; `count` -1: as much as there is place for.
///
/// # Safety
/// `size` places, and a string; or null.
unsafe fn copy<C: Char>(to: u64, size: u64, from: u64, count: u64, name: &CStr) -> u64 {
    let (to, from, zero) = (to as *mut C, from as *const C, C::from(0));
    if count == 0 && to.is_null() && size == 0 {
        return 0;
    }
    if to.is_null() || size == 0 {
        return int(refuse(INVAL, name, c"null or empty destination"));
    }
    // SAFETY: the caller's promise: `size` places.
    unsafe {
        if count == 0 {
            *to = zero;
            return 0;
        }
        if from.is_null() {
            *to = zero;
            return int(refuse(INVAL, name, c"null source"));
        }
        let mut n = 0;
        while n < size && n < count && *from.add(n as usize) != zero {
            *to.add(n as usize) = *from.add(n as usize);
            n += 1;
        }
        if n < size {
            *to.add(n as usize) = zero;
            return 0;
        }
        if count == u64::MAX {
            *to.add(size as usize - 1) = zero;
            return int(TRUNCATE);
        }
        *to = zero;
        int(refuse(RANGE, name, c"buffer too small"))
    }
}

calls! {
    tolower(c) { int(if (b'A' as i32..=b'Z' as i32).contains(&(c as i32)) { c as i32 + 32 } else { c as i32 }) }
    toupper(c) { int(if (b'a' as i32..=b'z' as i32).contains(&(c as i32)) { c as i32 - 32 } else { c as i32 }) }

    strcmp(a, b) { sign(host::strcmp(a as *const c_char, b as *const c_char)) }
    strncmp(a, b, n) { sign(host::strncmp(a as *const c_char, b as *const c_char, n as usize)) }
    strcoll(a, b) { int(host::strcmp(a as *const c_char, b as *const c_char).signum()) }
    strlen(s) { length(s) as u64 }
    strcpy(to, from) {
        std::ptr::copy_nonoverlapping(from as *const u8, to as *mut u8, length(from) + 1);
        to
    }
    /// The rest of the `n` places becomes 0.
    strncpy(to, from, n) {
        let (to, n) = (to as *mut u8, n as usize);
        let mut i = 0;
        for c in chars(from as *const u8).take(n) {
            *to.add(i) = c;
            i += 1;
        }
        to.add(i).write_bytes(0, n - i);
        to as u64
    }
    strncat(to, from, n) {
        let mut end = (to as *mut u8).add(length(to));
        for c in chars(from as *const u8).take(n as usize) {
            *end = c;
            end = end.add(1);
        }
        *end = 0;
        to
    }
    strcspn(s, set) {
        let set = whole(set as *const u8);
        chars(s as *const u8).take_while(|c| !set.contains(c)).count() as u64
    }
    strpbrk(s, set) {
        let set = whole(set as *const u8);
        first(s, |c| set.contains(&c))
    }
    strchr(s, c) { if c as u8 == 0 { s + length(s) as u64 } else { first(s, |x| x == c as u8) } }
    strrchr(s, c) { last(s, c as u8) }
    strstr(s, what) { find::<u8>(s, what) }
    strcpy_s(to, size, from) {
        if to != 0 && size != 0 && from != 0 && length(from) as u64 >= size {
            *(to as *mut u8) = 0;
            return int(refuse(RANGE, c"strcpy_s", c"buffer too small"));
        }
        copy::<u8>(to, size, from, u64::MAX - 1, c"strcpy_s")
    }
    strncpy_s(to, size, from, count) { copy::<u8>(to, size, from, count, c"strncpy_s") }

    wcslen(s) { chars(s as *const u16).count() as u64 }
    wcsnlen(s, most) { chars(s as *const u16).take(most as usize).count() as u64 }
    wcsncmp(a, b, n) {
        let of = |s: u64| chars(s as *const u16).take(n as usize);
        int(of(a).cmp(of(b)) as i32)
    }
    wcsrchr(s, c) { last(s, c as u16) }
    wcsstr(s, what) { find::<u16>(s, what) }
    wcsncpy_s(to, size, from, count) { copy::<u16>(to, size, from, count, c"wcsncpy_s") }
    lstrlen_a(s) { if s == 0 { 0 } else { int(length(s) as i32) } }
    lstrlen_w(s) { if s == 0 { 0 } else { int(chars(s as *const u16).count() as i32) } }

    atoi(s) { integer(s as *const u8, 10, 32, true).0 }
    strtol(s, end, base) { with_end::<u8>(s, end, integer(s as *const u8, base as i32, 32, true)) }
    strtoul(s, end, base) { with_end::<u8>(s, end, integer(s as *const u8, base as i32, 32, false)) }
    wcstoull(s, end, base) { with_end::<u16>(s, end, integer(s as *const u16, base as i32, 64, false)) }
}
/// # Safety
/// `end`: null or a place for a pointer.
unsafe fn with_end<C>(text: u64, end: u64, (value, used): (u64, usize)) -> u64 {
    if end != 0 {
        // SAFETY: the caller's promise.
        unsafe { *(end as *mut u64) = text + (used * size_of::<C>()) as u64 }
    }
    value
}
pub fn digit(c: impl Into<u32>) -> u32 {
    char::from_u32(c.into()).and_then(|c| c.to_digit(36)).unwrap_or(99)
}
/// The number at the start of a string, by the rules of `strtol` and `strtoul` for that many bits, and how many characters
/// it took.
///
/// # Safety
/// A string.
pub unsafe fn integer<C: Char>(text: *const C, base: i32, bits: u32, signed: bool) -> (u64, usize) {
    // SAFETY: the caller's promise; nothing after the 0 is asked for.
    let at = |i: usize| -> u32 { unsafe { text.add(i).read() }.into() };
    let is = |i: usize, c: u8| at(i) | 0x20 == c.into();
    if !matches!(base, 0 | 2..=36) {
        refuse(INVAL, c"strtol", c"invalid base");
        return (0, 0);
    }
    let mut i = 0;
    while is_space(at(i)) {
        i += 1;
    }
    let negative = at(i) == b'-'.into();
    if negative || at(i) == b'+'.into() {
        i += 1;
    }
    let zero = at(i) == b'0'.into();
    let hexadecimal = zero && is(i + 1, b'x');
    let base = match base {
        0 if hexadecimal => 16,
        0 if zero => 8,
        0 => 10,
        _ => base as u32,
    };
    if base == 16 && hexadecimal {
        i += 2; /* nothing after it: then it is no number at all */
    }
    let most = u64::MAX >> (64 - bits);
    let (start, mut value, mut over) = (i, 0u64, false);
    while digit(at(i)) < base {
        match value.checked_mul(base.into()).and_then(|v| v.checked_add(digit(at(i)).into())) {
            Some(v) => value = v,
            None => over = true,
        }
        i += 1;
    }
    if i == start {
        return (0, 0);
    }
    let limit = if signed { (most >> 1) + u64::from(negative) } else { most };
    if over || value > limit {
        set_errno(RANGE);
        return (limit, i);
    }
    (if negative { value.wrapping_neg() & most } else { value }, i)
}

/// With the game's `errno`, and not a change of the host's.
fn converted<T>(convert: impl FnOnce() -> T) -> T {
    use crate::boot_files::{host_errno, set_host_errno};
    let before = host_errno();
    set_host_errno(0);
    let value = convert();
    if host_errno() == RANGE {
        set_errno(RANGE);
    }
    set_host_errno(before);
    value
}
/// One with a point; the game is not told when it is too large.
///
/// # Safety
/// See `strtod`.
pub unsafe fn number(text: u64, end: u64) -> f64 {
    // SAFETY: the caller's promise.
    unsafe { host::strtod(text as *const c_char, end as *mut *mut c_char) }
}
/// # Safety
/// A string; null or a place for a pointer.
pub unsafe extern "C" fn strtod(text: u64, end: u64) -> f64 {
    // SAFETY: the caller's promise.
    converted(|| unsafe { number(text, end) })
}
/// # Safety
/// See `strtod`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_guest_strtof(text: u64, end: u64) -> f32 {
    // SAFETY: the caller's promise.
    converted(|| unsafe { host::strtof(text as *const c_char, end as *mut *mut c_char) })
}
