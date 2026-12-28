//! `sscanf`
use super::{
    format::{Arguments, Length as Len, digits},
    text::{digit, integer, is_space, number},
    *,
};
use error::*;

/// Each text comes with the size of its place.
const SECURE: u64 = 0x1;

struct Input {
    text: *const u8,
    at: usize,
    end: usize,
}
impl Input {
    /// # Safety
    /// The text ends with 0 or at `end`.
    unsafe fn next(&mut self) -> Option<u8> {
        if self.at == self.end {
            return None;
        }
        // SAFETY: the caller's promise; it does not go past the 0.
        let c = unsafe { *self.text.add(self.at) };
        (c != 0).then(|| {
            self.at += 1;
            c
        })
    }
    /// The next one, still there.
    ///
    /// # Safety
    /// See `next`.
    unsafe fn peek(&mut self) -> Option<u8> {
        // SAFETY: the caller's promise.
        let c = unsafe { self.next() };
        self.at -= usize::from(c.is_some());
        c
    }
    /// # Safety
    /// See `next`.
    unsafe fn next_if(&mut self, fits: impl FnOnce(u8) -> bool) -> Option<u8> {
        // SAFETY: the caller's promise.
        unsafe { self.peek().filter(|c| fits(*c)).and_then(|_| self.next()) }
    }
    /// # Safety
    /// See `next`.
    unsafe fn spaces(&mut self) {
        // SAFETY: the caller's promise.
        while unsafe { self.next_if(is_space) }.is_some() {}
    }
}
/// The characters between `[` and `]`, where `p` goes to. None: there is no `]`.
fn set(at: impl Fn(usize) -> u8, p: &mut usize) -> Option<[bool; 256]> {
    let not = at(*p) == b'^';
    *p += usize::from(not);
    let (mut set, first) = ([false; 256], *p);
    loop {
        match (at(*p), at(*p + 1), at(*p + 2)) {
            (0, ..) => return None,
            (b']', ..) if *p != first => break,
            (from, b'-', to) if to != 0 && to != b']' && from != b']' => {
                (from..=to).for_each(|c| set[usize::from(c)] = true);
                *p += 3;
            }
            (c, ..) => {
                set[usize::from(c)] = true;
                *p += 1;
            }
        }
    }
    Some(set.map(|c| c != not))
}

/// How many were read, or -1: the input was over before the first.
///
/// # Safety
/// `text` ends with 0 or after `count`, `format` is a string, and `arguments` a list of the places that it asks for.
pub unsafe fn scan(options: u64, text: *const u8, count: usize, format: *const u8, arguments: u64) -> i32 {
    let (mut input, mut arguments) = (Input { text, at: 0, end: count }, Arguments(arguments));
    let (mut assigned, mut any) = (0, false);
    // SAFETY: the caller's promise, for all of it: only what the format asks for is read and written.
    unsafe {
        let format = whole(format);
        let at = |i: usize| format.get(i).copied().unwrap_or(0);
        let mut p = 0;
        /* what does not fit ends it */
        macro_rules! stop {
            () => {
                return if input.peek().is_none() && !any { -1 } else { assigned }
            };
        }
        while p < format.len() {
            let c = at(p);
            p += 1;
            if is_space(c) {
                input.spaces();
                continue;
            }
            if c != b'%' || at(p) == b'%' {
                if c == b'%' {
                    p += 1;
                    input.spaces();
                }
                if input.next_if(|x| x == c).is_none() {
                    stop!();
                }
                any |= c != b'%';
                continue;
            }
            let kept = at(p) != b'*';
            p += usize::from(!kept);
            let width = digits(at, &mut p) as usize;
            let (length, taken) = Len::read(|i| at(p + i), false);
            p += taken;
            let kind = at(p);
            p += 1;
            if kind == 0 {
                return assigned;
            }
            let most = if width == 0 { usize::MAX } else { width };
            if !matches!(kind, b'c' | b'[' | b'n') {
                input.spaces();
            }
            match kind {
                b'n' => {
                    if kept {
                        let to = arguments.next();
                        match length {
                            Len::Ll | Len::I64 => *(to as *mut u64) = input.at as u64,
                            Len::H => *(to as *mut u16) = input.at as u16,
                            _ => *(to as *mut u32) = input.at as u32,
                        }
                    }
                }
                b'd' | b'i' | b'u' | b'o' | b'x' | b'X' => {
                    let mut token = Vec::new();
                    let mut base = match kind {
                        b'o' => 8,
                        b'x' | b'X' => 16,
                        b'i' => 0,
                        _ => 10,
                    };
                    macro_rules! take {
                        ($fits:expr) => {
                            if token.len() < most
                                && let Some(c) = input.next_if($fits)
                            {
                                token.push(c);
                                true
                            } else {
                                false
                            }
                        };
                    }
                    take!(|c| c == b'-' || c == b'+');
                    if matches!(base, 0 | 16) && take!(|c| c == b'0') {
                        if take!(|c| c | 0x20 == b'x') {
                            base = 16;
                        } else if base == 0 {
                            base = 8;
                        }
                    }
                    if base == 0 {
                        base = 10;
                    }
                    while take!(|c| digit(c) < base) {}
                    if !token.iter().any(u8::is_ascii_hexdigit) {
                        stop!();
                    }
                    any = true;
                    if kept {
                        token.push(0);
                        let (v, _) = integer(token.as_ptr(), base as i32, 64, matches!(kind, b'd' | b'i'));
                        let to = arguments.next();
                        match length.bits() {
                            64 => *(to as *mut u64) = v,
                            16 => *(to as *mut u16) = v as u16,
                            8 => *(to as *mut u8) = v as u8,
                            _ => *(to as *mut u32) = v as u32,
                        }
                        assigned += 1;
                    }
                }
                b'e' | b'E' | b'f' | b'F' | b'g' | b'G' | b'a' | b'A' => {
                    let (start, mut token) = (input.at, Vec::new());
                    let part = |c: u8| c.is_ascii_hexdigit() || b".+-xXpPiInNty".contains(&c);
                    while token.len() < most
                        && let Some(c) = input.next_if(part)
                    {
                        token.push(c);
                    }
                    let over = input.peek().is_none();
                    token.push(0);
                    let mut end = 0u64;
                    let v = number(token.as_ptr() as u64, &raw mut end as u64);
                    let used = (end - token.as_ptr() as u64) as usize;
                    input.at = start + used; /* what was not used goes back */
                    if used == 0 {
                        return if over && !any { -1 } else { assigned };
                    }
                    any = true;
                    if kept {
                        let to = arguments.next();
                        match length {
                            Len::L | Len::BigL | Len::Ll => *(to as *mut f64) = v,
                            _ => *(to as *mut f32) = v as f32,
                        }
                        assigned += 1;
                    }
                }
                b's' | b'c' | b'[' => {
                    let fits = match kind {
                        b'[' => {
                            let Some(set) = set(at, &mut p) else { return assigned };
                            p += 1;
                            set
                        }
                        b's' => std::array::from_fn(|c| !is_space(c as u32)),
                        _ => [true; 256],
                    };
                    let one = kind == b'c';
                    let most = if one { width.max(1) } else { most };
                    let to = if kept { arguments.next() as *mut u8 } else { std::ptr::null_mut() };
                    /* places for characters; the last one is for the 0 */
                    let size = if kept && options & SECURE != 0 { arguments.next() as u32 as usize } else { usize::MAX };
                    let room = if one { size } else { size.saturating_sub(1) };
                    let mut n = 0;
                    while n < most
                        && let Some(c) = input.next_if(|c| fits[usize::from(c)])
                    {
                        if kept {
                            if n >= room {
                                if size > 0 {
                                    *to = 0;
                                }
                                set_errno(NOMEM);
                                return assigned;
                            }
                            *to.add(n) = c;
                        }
                        n += 1;
                    }
                    if n == 0 {
                        stop!();
                    }
                    any = true;
                    if kept {
                        if !one {
                            *to.add(n) = 0;
                        }
                        assigned += 1;
                    }
                }
                _ => {
                    refuse(INVAL, c"sscanf", c"unsupported conversion");
                    return assigned;
                }
            }
        }
    }
    assigned
}
calls! {
    vsscanf(options, text, count, format, _locale, arguments) {
        if text == 0 || format == 0 {
            refuse(INVAL, c"__stdio_common_vsscanf", c"null argument");
            return int(-1);
        }
        int(scan(options, text as *const u8, count as usize, format as *const u8, arguments))
    }
}
