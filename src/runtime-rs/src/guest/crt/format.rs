//! The `printf` family.
use super::*;
use error::*;

/* the options of `__stdio_common_v*printf` */
const OLD_TERMINATION: u64 = 0x1;
const C99: u64 = 0x2;
/// In wide output `%s` is wide and `%S` is not.
const OLD_WIDE: u64 = 0x4;
const OLD_SPECIAL: u64 = 0x8;
const THREE_DIGITS: u64 = 0x10;
/// A half goes to the even digit, not up.
const HALF_TO_EVEN: u64 = 0x20;

/// How long an argument is.
#[derive(Clone, Copy, PartialEq)]
pub enum Length {
    None,
    Hh,
    H,
    L,
    Ll,
    BigL,
    I32,
    I64,
    W,
}
use Length as Len;
impl Length {
    pub fn bits(self) -> u32 {
        match self {
            Len::Hh => 8,
            Len::H => 16,
            Len::Ll | Len::I64 => 64,
            _ => 32,
        }
    }
    /// The one that starts there, and how many characters it takes. `w`: whether `%ws` exists.
    pub fn read(at: impl Fn(usize) -> u8, w: bool) -> (Self, usize) {
        match (at(0), at(1)) {
            (b'h', b'h') => (Len::Hh, 2),
            (b'h', _) => (Len::H, 1),
            (b'l', b'l') => (Len::Ll, 2),
            (b'l', _) => (Len::L, 1),
            (b'L', _) => (Len::BigL, 1),
            (b'w', _) if w => (Len::W, 1),
            (b'I', b'6') if at(2) == b'4' => (Len::I64, 3),
            (b'I', b'3') if at(2) == b'2' => (Len::I32, 3),
            (b'j' | b'z' | b't' | b'I', _) => (Len::I64, 1),
            _ => (Len::None, 0),
        }
    }
}
/// Microsoft's `va_list`.
pub struct Arguments(pub u64);
impl Arguments {
    /// # Safety
    /// There is one more.
    pub unsafe fn next(&mut self) -> u64 {
        // SAFETY: the caller's promise.
        let v = unsafe { *(self.0 as *const u64) };
        self.0 += 8;
        v
    }
}
#[derive(Clone, Copy, Default)]
struct Flags {
    left: bool,
    sign: bool,
    space: bool,
    other: bool,
    zero: bool,
}
impl Flags {
    fn sign(self, negative: bool) -> &'static str {
        match self {
            _ if negative => "-",
            Self { sign: true, .. } => "+",
            Self { space: true, .. } => " ",
            _ => "",
        }
    }
}
enum Body<'a> {
    Narrow(Vec<u8>),
    /// The game's own text.
    Bytes(&'a [u8]),
    Wide(&'a [u16]),
    One(u16),
}

/// Writes the text for this format to `out`, part by part. Whether all of it was good, and how many bytes it is so far.
///
/// # Safety
/// `format` is a string, `arguments` a list of what it asks for.
pub unsafe fn format<C: Char>(options: u64, format: *const C, arguments: u64, name: &CStr, out: &mut dyn FnMut(&[u8])) -> (bool, usize) {
    let mut written = 0;
    let mut put = |bytes: &[u8]| {
        if !bytes.is_empty() {
            out(bytes);
        }
        written += bytes.len();
    };
    // SAFETY: the caller's promise.
    let good = unsafe { write(options, whole(format), Arguments(arguments), &mut put) };
    if let Err((error, detail)) = good {
        match detail {
            Some(detail) => _ = refuse(error, name, detail),
            None => set_errno(error),
        }
    }
    (good.is_ok(), written)
}
/// # Safety
/// See `format`.
unsafe fn write<C: Char>(options: u64, format: &[C], mut arguments: Arguments, put: &mut dyn FnMut(&[u8])) -> Result<(), (i32, Option<&'static CStr>)> {
    let old_wide = size_of::<C>() == 2 && options & OLD_WIDE != 0;
    let percent = C::from(b'%');
    /* what is not ASCII has no meaning here */
    let at = |i: usize| format.get(i).map_or(0, |c| u8::try_from((*c).into()).unwrap_or(0xff));
    let mut p = 0;
    while p < format.len() {
        if format[p] != percent {
            let end = format[p..].iter().position(|c| *c == percent).map_or(format.len(), |n| p + n);
            put(bytes(&format[p..end]));
            p = end;
            continue;
        }
        p += 1;
        /* also "%5%": one of them, and no spaces */
        let mut end = p;
        while matches!(at(end), b'-' | b'+' | b' ' | b'#' | b'0'..=b'9' | b'.') {
            end += 1;
        }
        if at(end) == b'%' {
            put(bytes(&[percent]));
            p = end + 1;
            continue;
        }
        let mut flags = Flags::default();
        loop {
            match at(p) {
                b'-' => flags.left = true,
                b'+' => flags.sign = true,
                b' ' => flags.space = true,
                b'#' => flags.other = true,
                b'0' => flags.zero = true,
                _ => break,
            }
            p += 1;
        }
        // SAFETY: the caller's promise: the format asks for this argument.
        let mut number = |p: &mut usize| unsafe {
            if at(*p) == b'*' {
                *p += 1;
                return arguments.next() as i32;
            }
            digits(at, p)
        };
        let width = number(&mut p);
        flags.left |= width < 0;
        let width = width.unsigned_abs() as usize;
        let precision = if at(p) == b'.' {
            p += 1;
            usize::try_from(number(&mut p)).ok()
        } else {
            None
        };
        let (length, taken) = Len::read(|i| at(p + i), true);
        p += taken;
        let kind = at(p);
        p += 1;
        if kind == 0 {
            return Err((INVAL, Some(c"incomplete format specification")));
        }
        // SAFETY: the caller's promise: the format asks for this argument.
        let mut argument = || unsafe { arguments.next() };
        let (mut prefix, mut numeric) = (String::new(), true);
        /* whether a text or a character is of the wide kind */
        let wide = match length {
            Len::L | Len::W => true,
            Len::H | Len::Hh => false,
            _ => old_wide,
        };
        let body = match kind {
            b'd' | b'i' | b'u' | b'o' | b'x' | b'X' => {
                let unused = 64 - length.bits();
                let v = argument() << unused;
                let signed = matches!(kind, b'd' | b'i');
                let (negative, v) = if signed { ((v as i64) < 0, (v as i64 >> unused).unsigned_abs()) } else { (false, v >> unused) };
                let mut text = match kind {
                    b'o' => format!("{v:o}"),
                    b'x' => format!("{v:x}"),
                    b'X' => format!("{v:X}"),
                    _ => v.to_string(),
                };
                if let Some(precision) = precision {
                    flags.zero = false;
                    if v == 0 && precision == 0 {
                        text.clear();
                    }
                    text.insert_str(0, &"0".repeat(precision.saturating_sub(text.len())));
                }
                if flags.other && kind == b'o' && !text.starts_with('0') {
                    text.insert(0, '0');
                }
                if flags.other && v != 0 && matches!(kind, b'x' | b'X') {
                    prefix = format!("0{}", kind as char);
                }
                if signed {
                    prefix = flags.sign(negative).into();
                }
                Body::Narrow(text.into())
            }
            b'p' => Body::Narrow(format!("{:016X}", argument()).into()),
            b'F' if options & OLD_SPECIAL != 0 => continue, /* the old runtime did not have it */
            b'e' | b'E' | b'f' | b'F' | b'g' | b'G' | b'a' | b'A' => {
                let v = Float(argument());
                prefix = flags.sign(v.negative()).into();
                let mut text = match v.special() {
                    Some(special) if options & OLD_SPECIAL != 0 => old_special(special, kind, precision, flags, options),
                    Some(special) => {
                        flags.zero = false;
                        special.name().into()
                    }
                    None => v.text(kind, precision, flags.other, options),
                };
                if kind.is_ascii_uppercase() {
                    text.make_ascii_uppercase();
                }
                if matches!(kind, b'a' | b'A') && text.as_bytes().get(1).is_some_and(|c| *c | 0x20 == b'x') {
                    prefix.extend(text.drain(..2));
                }
                Body::Narrow(text.into())
            }
            b'c' | b'C' => {
                numeric = false;
                let v = argument();
                if if kind == b'C' { !old_wide } else { wide } { Body::One(v as u16) } else { Body::Narrow(vec![v as u8]) }
            }
            b's' | b'S' | b'Z' => {
                numeric = false;
                let v = argument();
                let most = precision.unwrap_or(usize::MAX);
                // SAFETY: the caller's promise: a string, of which no more is read than is asked for, or `ANSI_STRING` and
                // `UNICODE_STRING`: a length in bytes, and at 8 the text.
                unsafe {
                    if kind == b'Z' {
                        let text = if v == 0 { 0 } else { *((v + 8) as *const u64) };
                        if text == 0 {
                            Body::Bytes(b"(null)")
                        } else {
                            let length = usize::from(*(v as *const u16));
                            if wide { Body::Wide(part(text, length / 2)) } else { Body::Bytes(part(text, length)) }
                        }
                    } else if v == 0 {
                        Body::Bytes(&b"(null)"[..most.min(6)])
                    } else if if kind == b'S' { !old_wide } else { wide } {
                        Body::Wide(part(v, chars(v as *const u16).take(most).count()))
                    } else {
                        Body::Bytes(part(v, chars(v as *const u8).take(most).count()))
                    }
                }
            }
            b'n' => return Err((INVAL, Some(c"%n is disabled (_set_printf_count_output not enabled)"))),
            _ => return Err((INVAL, Some(c"invalid conversion specifier"))),
        };
        let length = match &body {
            Body::Narrow(text) => text.len(),
            Body::Bytes(text) => text.len(),
            Body::Wide(text) => text.len(),
            Body::One(_) => 1,
        };
        let padding = width.saturating_sub(length + prefix.len());
        let zeros = flags.zero && numeric;
        let pad = |wanted: bool, c: u8, put: &mut dyn FnMut(&[u8])| {
            if wanted {
                (0..padding).for_each(|_| put(bytes(&[C::from(c)])));
            }
        };
        pad(!flags.left && !zeros, b' ', put);
        narrow::<C>(prefix.as_bytes(), put);
        pad(!flags.left && zeros, b'0', put);
        match body {
            Body::Narrow(text) => narrow::<C>(&text, put),
            Body::Bytes(text) => narrow::<C>(text, put),
            Body::Wide(text) => from_wide::<C>(text, put)?,
            Body::One(c) => from_wide::<C>(&[c], put)?,
        }
        pad(flags.left, b' ', put);
    }
    Ok(())
}
/// A number in the format; 0 when there is none.
pub fn digits(at: impl Fn(usize) -> u8, p: &mut usize) -> i32 {
    let mut v = 0i32;
    while let c @ b'0'..=b'9' = at(*p) {
        v = v.saturating_mul(10).saturating_add((c - b'0').into());
        *p += 1;
    }
    v
}
/// # Safety
/// That many are there, as long as the text is used.
unsafe fn part<'a, T>(text: u64, count: usize) -> &'a [T] {
    // SAFETY: the caller's promise.
    unsafe { std::slice::from_raw_parts(text as *const T, count) }
}
fn bytes<C: Char>(text: &[C]) -> &[u8] {
    // SAFETY: characters are plain numbers.
    unsafe { std::slice::from_raw_parts(text.as_ptr().cast(), size_of_val(text)) }
}
fn narrow<C: Char>(text: &[u8], put: &mut dyn FnMut(&[u8])) {
    if size_of::<C>() == 1 {
        put(text);
    } else {
        put(bytes(&text.iter().map(|c| C::from(*c)).collect::<Vec<_>>()));
    }
}
/// The "C" locale has no narrow character for one above 255.
fn from_wide<C: Char>(text: &[u16], put: &mut dyn FnMut(&[u8])) -> Result<(), (i32, Option<&'static CStr>)> {
    if size_of::<C>() == 2 {
        put(bytes(text));
        return Ok(());
    }
    for c in text {
        put(&[u8::try_from(*c).map_err(|_| (ILSEQ, None))?]);
    }
    Ok(())
}

/* ---- numbers with a point */
#[derive(Clone, Copy, PartialEq)]
enum Special {
    Infinity,
    Signalling,
    /// What an x86 processor gives when there is no answer.
    Indefinite,
    Quiet,
}
impl Special {
    fn name(self) -> &'static str {
        match self {
            Self::Infinity => "inf",
            Self::Signalling => "nan(snan)",
            Self::Indefinite => "nan(ind)",
            Self::Quiet => "nan",
        }
    }
}
/// The old runtime took "1#INF" and the like for the digits of a number, and rounded them as such ('#' and 1 is '$').
fn old_special(special: Special, kind: u8, precision: Option<usize>, flags: Flags, options: u64) -> String {
    let digits: &[u8] = match special {
        Special::Infinity => b"#INF",
        Special::Signalling => b"#SNAN",
        Special::Indefinite => b"#IND",
        Special::Quiet => b"#QNAN",
    };
    let kind = kind.to_ascii_lowercase();
    let precision = precision.unwrap_or(if kind == b'a' { 13 } else { 6 });
    let wanted = if kind == b'g' { precision.max(1) - 1 } else { precision };
    let mut kept: Vec<u8> = digits.iter().copied().chain(std::iter::repeat(b'0')).take(wanted).collect();
    if digits.get(wanted).is_some_and(|c| *c >= b'5')
        && let Some(last) = kept.last_mut()
    {
        *last += 1; /* there is no 9 among them */
    }
    let mut text = String::from("1");
    if wanted > 0 || flags.other {
        text.push('.');
        text.extend(kept.iter().map(|c| *c as char));
    }
    match kind {
        b'g' if !flags.other && wanted > 0 => text.truncate(text.trim_end_matches('0').trim_end_matches('.').len()),
        b'e' => text += if options & THREE_DIGITS != 0 { "e+000" } else { "e+00" },
        b'a' => text = format!("0x{text}p+0"),
        _ => {}
    }
    text
}
/// A `double`, by its bits: our sums must not depend on the rules that the game set for the processor.
#[derive(Clone, Copy)]
struct Float(u64);
const FRACTION: u64 = (1 << 52) - 1;
impl Float {
    fn negative(self) -> bool {
        self.0 >> 63 != 0
    }
    fn exponent(self) -> i32 {
        (self.0 >> 52 & 0x7ff) as i32
    }
    fn special(self) -> Option<Special> {
        let fraction = self.0 & FRACTION;
        (self.exponent() == 0x7ff).then_some(match fraction {
            0 => Special::Infinity,
            _ if fraction >> 51 == 0 => Special::Signalling,
            _ if self.negative() && fraction == 1 << 51 => Special::Indefinite,
            _ => Special::Quiet,
        })
    }
    /// Without its sign: an odd number, and the power of 2 to multiply it with. None: 0.
    fn odd(self) -> Option<(u64, i32)> {
        let (fraction, exponent) = (self.0 & FRACTION, self.exponent());
        let whole = if exponent == 0 { fraction } else { fraction | 1 << 52 };
        let zeros = whole.trailing_zeros();
        (whole != 0).then(|| (whole >> zeros, exponent.max(1) - 1075 + zeros as i32))
    }
    /// Whether it is just in the middle between two numbers with that many digits after the point (before it: less than 0).
    fn half(self, digits: i32) -> bool {
        self.odd()
            .is_some_and(|(odd, power)| power == -digits - 1 && (digits >= 0 || 5u64.checked_pow(digits.unsigned_abs()).is_some_and(|fives| odd % fives == 0)))
    }
    fn size(self) -> f64 {
        f64::from_bits(self.0 & (u64::MAX >> 1))
    }
    /// Its text without a sign, small letters.
    fn text(self, kind: u8, precision: Option<usize>, other: bool, options: u64) -> String {
        let up = options & HALF_TO_EVEN == 0;
        let three = options & THREE_DIGITS != 0;
        match (kind.to_ascii_lowercase(), precision.unwrap_or(6)) {
            (b'a', _) => self.hexadecimal(precision.unwrap_or(13), other),
            (b'f', digits) => self.fixed(digits, other, up),
            (b'e', digits) => with_exponent(self.scientific(digits, other, up), three),
            (_, digits) => {
                let digits = digits.max(1);
                let (mut text, power) = self.scientific(digits - 1, other, up);
                let scientific = power < -4 || power >= digits as i32;
                if !scientific {
                    text = self.fixed((digits as i32 - 1 - power) as usize, other, up);
                }
                if !other && text.contains('.') {
                    text.truncate(text.trim_end_matches('0').trim_end_matches('.').len());
                }
                if scientific { with_exponent((text, power), three) } else { text }
            }
        }
    }
    fn fixed(self, digits: usize, point: bool, up: bool) -> String {
        let shown = digits.min(MOST_DIGITS);
        let mut text = if up && self.half(shown as i32) { raised(format!("{:.*}", shown + 1, self.size())) } else { format!("{:.*}", shown, self.size()) };
        if digits == 0 && point {
            text.push('.');
        }
        text.extend(std::iter::repeat_n('0', digits - shown));
        text
    }
    /// The digits, and the power of 10.
    fn scientific(self, digits: usize, point: bool, up: bool) -> (String, i32) {
        let shown = digits.min(MOST_DIGITS);
        let split = |text: String| {
            let (digits, power) = text.split_once('e').unwrap_or((&text, "0"));
            (digits.to_string(), power.parse().unwrap_or(0))
        };
        let (mut text, mut power) = split(format!("{:.*e}", shown, self.size()));
        if up && self.half(shown as i32 - power) {
            (text, power) = split(format!("{:.*e}", shown + 1, self.size()));
            text = raised(text); /* never 10: a 9 is odd, and went up with its power already */
        }
        if digits == 0 && point {
            text.push('.');
        }
        text.extend(std::iter::repeat_n('0', digits - shown));
        (text, power)
    }
    fn hexadecimal(self, digits: usize, point: bool) -> String {
        let (fraction, exponent) = (self.0 & FRACTION, self.exponent());
        let mut v = if exponent == 0 { fraction } else { fraction | 1 << 52 };
        let power = if v == 0 { 0 } else { exponent.max(1) - 1023 };
        let dropped = 4 * 13usize.saturating_sub(digits);
        if dropped > 0 {
            let (half, rest) = (1 << (dropped - 1), v & ((1 << dropped) - 1));
            v >>= dropped;
            v += u64::from(rest > half || rest == half && v & 1 == 1);
            v <<= dropped;
        }
        let mut text = format!("0x{:x}", v >> 52);
        if digits > 0 || point {
            text.push('.');
        }
        text.extend(format!("{:013x}", v & FRACTION).chars().chain(std::iter::repeat('0')).take(digits));
        format!("{text}p{power:+}")
    }
}
/// No `double` has more digits after its point.
const MOST_DIGITS: usize = 1100;
/// One digit less than this exact text, whose last one is a 5; it goes up.
fn raised(text: String) -> String {
    let mut text = text.into_bytes();
    text.pop();
    if text.last() == Some(&b'.') {
        text.pop();
    }
    for c in text.iter_mut().rev() {
        match c {
            b'.' => {}
            b'9' => *c = b'0',
            _ => {
                *c += 1;
                return text.iter().map(|c| *c as char).collect();
            }
        }
    }
    std::iter::once('1').chain(text.iter().map(|c| *c as char)).collect()
}
fn with_exponent((text, power): (String, i32), three: bool) -> String {
    format!("{text}e{}{:0width$}", if power < 0 { '-' } else { '+' }, power.unsigned_abs(), width = if three { 3 } else { 2 })
}

/* ---- to a place of the game */
/// # Safety
/// `to`: null or `count` places; the rest as for `format`.
unsafe fn to_buffer<C: Char>(options: u64, to: u64, count: u64, text: u64, arguments: u64, name: &CStr) -> i32 {
    let (to, count) = (to as *mut C, count as usize);
    if text == 0 {
        refuse(INVAL, name, c"null format");
        return -1;
    }
    if count != 0 && to.is_null() {
        refuse(INVAL, name, c"null buffer");
        return -1;
    }
    let mut used = 0;
    // SAFETY: the caller's promise; no more than `count` places are written, here and below.
    let (good, written) = unsafe {
        let mut put = |bytes: &[u8]| {
            let n = (bytes.len() / size_of::<C>()).min(count - used);
            to.add(used).cast::<u8>().copy_from_nonoverlapping(bytes.as_ptr(), n * size_of::<C>());
            used += n;
        };
        let printf = if size_of::<C>() == 1 { c"printf" } else { c"wprintf" };
        format(options, text as *const C, arguments, printf, &mut |bytes| {
            if count > 0 {
                put(bytes)
            }
        })
    };
    let total = written / size_of::<C>();
    let result = if good { i32::try_from(total).unwrap_or(-1) } else { -1 };
    // SAFETY: see above.
    let end = |at: usize| unsafe { *to.add(at) = C::from(0) };
    if to.is_null() {
        return result;
    }
    if options & OLD_TERMINATION != 0 {
        if !good || total > count || count == 0 && result != 0 {
            return -1;
        }
        if total < count {
            end(total);
        }
        return result;
    }
    if options & C99 != 0 {
        if count > 0 {
            end(if result < 0 { 0 } else { total.min(count - 1) });
        }
        return result;
    }
    if count == 0 {
        return -1;
    }
    end(used.min(count - 1));
    match good {
        false => -1,
        true if total >= count => -2,
        true => result,
    }
}
/// # Safety
/// See `to_buffer`.
unsafe fn to_buffer_s<C: Char>(options: u64, to: u64, count: u64, text: u64, arguments: u64, name: &CStr) -> i32 {
    if text == 0 {
        refuse(INVAL, name, c"null format");
        return -1;
    }
    if to == 0 || count == 0 {
        refuse(INVAL, name, c"null or empty buffer");
        return -1;
    }
    // SAFETY: the caller's promise.
    let result = unsafe { to_buffer::<C>(options & !(OLD_TERMINATION | C99), to, count, text, arguments, name) };
    if result < 0 {
        // SAFETY: the caller's promise: one place at least.
        unsafe { *(to as *mut C) = C::from(0) }
    }
    if result == -2 {
        refuse(RANGE, name, c"buffer too small");
        return -1;
    }
    result
}
calls! {
    vsprintf(options, to, count, text, _locale, arguments) { int(to_buffer::<u8>(options, to, count, text, arguments, c"__stdio_common_vsprintf")) }
    vswprintf(options, to, count, text, _locale, arguments) { int(to_buffer::<u16>(options, to, count, text, arguments, c"__stdio_common_vswprintf")) }
    vsprintf_s(options, to, count, text, _locale, arguments) { int(to_buffer_s::<u8>(options, to, count, text, arguments, c"__stdio_common_vsprintf_s")) }
    vswprintf_s(options, to, count, text, _locale, arguments) { int(to_buffer_s::<u16>(options, to, count, text, arguments, c"__stdio_common_vswprintf_s")) }
}

/// `gcrt::Sink`
#[repr(C)]
pub struct Sink {
    put: unsafe extern "C" fn(*mut c_void, *const c_void, usize),
    user: *mut c_void,
    written: usize,
    failed: bool,
}
impl Sink {
    /// # Safety
    /// See `format`; `put` can be called with `user`.
    unsafe fn format<C: Char>(&mut self, options: u64, text: *const C, arguments: u64, name: &CStr) -> bool {
        // SAFETY: the caller's promise.
        let (good, written) = unsafe {
            format(options, text, arguments, name, &mut |bytes| {
                if !self.failed {
                    (self.put)(self.user, bytes.as_ptr().cast(), bytes.len());
                }
            })
        };
        self.written += written;
        good
    }
}
mod ffi {
    use super::*;

    /// # Safety
    /// See `format`; the sink's function can be called with its pointer.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_format(options: u64, text: *const u8, arguments: u64, out: *mut Sink) -> bool {
        // SAFETY: the caller's promise.
        unsafe { (*out).format(options, text, arguments, c"printf") }
    }
    /// # Safety
    /// See `fgo_guest_format`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_format_wide(options: u64, text: *const u16, arguments: u64, out: *mut Sink) -> bool {
        // SAFETY: the caller's promise.
        unsafe { (*out).format(options, text, arguments, c"wprintf") }
    }
}
