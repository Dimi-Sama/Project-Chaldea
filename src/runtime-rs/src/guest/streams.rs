//! The text streams and the locale of Microsoft's C++ library, as far as the game imports them (contract:
//! `src/guest/boot/executor/guest_streams.h`).
//!
//! The game's own classes (string streams, file buffers) derive from these: the objects are the game's, laid out as MSVC 14.44
//! does, and the virtual functions of its buffers are called back in its code. Numbers are written with our `printf`, in the
//! format that `num_put` makes. There is one locale, "C". What is not here stops the game with a clear word: streams that
//! throw `ios_base::failure`, named locales, wide streams.
use super::{
    crt::format::format,
    eh::machine::{Cpu, Machine, Memory, R8, R9, RAX, RCX, RDX},
    sync::Recursive,
};
use std::{
    collections::HashMap,
    ffi::{CStr, CString, c_char, c_void},
    mem::ManuallyDrop,
    sync::{
        LazyLock, Mutex, OnceLock, PoisonError,
        atomic::{AtomicU32, Ordering::SeqCst},
    },
};

/* ios_base, then basic_ios */
const STANDARD: u64 = 0x08;
const STATE: u64 = 0x10;
const EXCEPTIONS: u64 = 0x14;
const FLAGS: u64 = 0x18;
const PRECISION: u64 = 0x20;
const WIDTH: u64 = 0x28;
const WORDS: u64 = 0x30;
const CALLBACKS: u64 = 0x38;
const LOCALE: u64 = 0x40;
const BUFFER: u64 = 0x48;
const TIE: u64 = 0x50;
const FILL: u64 = 0x58;
const IOS_BYTES: u64 = 0x60;

const EOF_BIT: i32 = 1;
const FAIL: i32 = 2;
const BAD: i32 = 4;
const STATES: i32 = 0x17;

const SKIP_SPACES: i32 = 0x1;
const UNIT_BUFFER: i32 = 0x2;
const UPPER: i32 = 0x4;
const SHOW_BASE: i32 = 0x8;
const SHOW_POINT: i32 = 0x10;
const SHOW_SIGN: i32 = 0x20;
const LEFT: i32 = 0x40;
const INTERNAL: i32 = 0x100;
const ADJUST: i32 = 0x1c0;
const DECIMAL: i32 = 0x200;
const OCTAL: i32 = 0x400;
const HEXADECIMAL: i32 = 0x800;
const BASE: i32 = 0xe00;
const SCIENTIFIC: i32 = 0x1000;
const FIXED: i32 = 0x2000;
const HEXADECIMAL_FLOAT: i32 = SCIENTIFIC | FIXED;

/* basic_streambuf<char>: its pointers, and the pointers to them that everybody uses */
const READ_FIRST: u64 = 0x08;
const WRITE_FIRST: u64 = 0x10;
const TO_READ_FIRST: u64 = 0x18;
const TO_WRITE_FIRST: u64 = 0x20;
const READ_NEXT: u64 = 0x28;
const WRITE_NEXT: u64 = 0x30;
const TO_READ_NEXT: u64 = 0x38;
const TO_WRITE_NEXT: u64 = 0x40;
const READ_COUNT: u64 = 0x48;
const WRITE_COUNT: u64 = 0x4c;
const TO_READ_COUNT: u64 = 0x50;
const TO_WRITE_COUNT: u64 = 0x58;
const BUFFER_LOCALE: u64 = 0x60;
const BUFFER_BYTES: u64 = 0x68;
/* its virtual functions */
const LOCK: u64 = 1;
const UNLOCK: u64 = 2;
const OVERFLOW: u64 = 3;
const UNDERFLOW: u64 = 6;
const UFLOW: u64 = 7;
const WRITE_MANY: u64 = 9;
const SEEK: u64 = 10;
const SYNC: u64 = 13;

const END: i32 = -1;

/// `fgo_guest_adapter`
type Adapter = unsafe extern "C" fn(*mut c_void, *mut Cpu);
/// `fgo_guest_streams_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    call: unsafe extern "C" fn(*mut c_void, *mut Cpu, u64, *const u64, i32, *mut u64) -> i32,
    does_nothing: unsafe extern "C" fn(u64) -> i32,
    unsupported: unsafe extern "C" fn(*mut c_void, *mut Cpu, *const c_char),
    log: unsafe extern "C" fn(*mut c_void, *const c_char),
    host_function: unsafe extern "C" fn(*const c_char, Adapter) -> u64,
    standard_error: unsafe extern "C" fn(*const c_void, usize),
}
static HOST: OnceLock<Host> = OnceLock::new();

/// A C++ exception of the game is passing: every function here returns at once.
struct Left;
type Flow<T = ()> = Result<T, Left>;

/* the library's own objects, that the game's code reads: places of 8 bytes, from the address `OWN` */
const LOCALE_TABLE: u64 = 0;
const CODECVT_TABLE: u64 = 3;
const IOS_TABLE: u64 = 13;
const BUFFER_TABLE: u64 = 14;
const ERROR_TABLE: u64 = 29;
/// Where the virtual base is, for the three kinds of streams: two numbers of 4 bytes each.
const ISTREAM_BASES: u64 = 44;
const OSTREAM_BASES: u64 = 45;
const IOSTREAM_BASES: u64 = 46;
/// `locale::_Locimp`: the one locale
const CLASSIC: u64 = 47;
/// a `std::locale`
const CLASSIC_LOCALE: u64 = 54;
const CODECVT_ID: u64 = 56;
const WIDE_CODECVT_ID: u64 = 57;
const BAD_OFFSET: u64 = 58;
const NAME: u64 = 59;
/// `std::cerr`: the pointer to its virtual base's place, and its `basic_ios`
const ERROR: u64 = 60;
const ERROR_BUFFER: u64 = ERROR + 1 + IOS_BYTES / 8;
const OWN_PLACES: usize = (ERROR_BUFFER + BUFFER_BYTES / 8) as usize;
static OWN: LazyLock<u64> = LazyLock::new(|| Box::leak(Box::new([0u64; OWN_PLACES])).as_mut_ptr() as u64);
fn own(place: u64) -> u64 {
    *OWN + 8 * place
}
/// In a `std::locale`, after 8 bytes of nothing.
const LOCALE_POINTER: u64 = 8;

/// The numbers of references that the library's objects have at their second place.
fn references(at: u64) -> &'static AtomicU32 {
    // SAFETY: the game's object, which is there as long as somebody has a reference; it changes the number with these calls.
    unsafe { AtomicU32::from_ptr((at + 8) as *mut u32) }
}
fn take(at: u64) {
    references(at).fetch_add(1, SeqCst);
}
/// Whether it was the last one.
fn give(at: u64) -> bool {
    references(at).fetch_sub(1, SeqCst) == 1
}
/// `new locale`
fn new_locale() -> u64 {
    take(own(CLASSIC));
    Box::into_raw(Box::new([0, own(CLASSIC)])) as u64
}
/// The state that a new `ios_base` has: `ios_base::_Init`.
fn start_ios(m: Memory, ios: u64) {
    for at in [STANDARD, WIDTH, WORDS, CALLBACKS] {
        m.set(ios + at, 0u64);
    }
    m.set(ios + STATE, 0u64); /* and what throws */
    m.set(ios + FLAGS, SKIP_SPACES | DECIMAL);
    m.set(ios + PRECISION, 6u64);
    m.set(ios + LOCALE, new_locale());
}
/// `basic_ios()`: nothing in it yet.
fn make_ios(m: Memory, ios: u64) {
    for at in (0..IOS_BYTES).step_by(8) {
        m.set(ios + at, 0u64);
    }
    m.set(ios, own(IOS_TABLE));
}
/// `basic_streambuf::_Init`: the pointers lead to its own.
fn start_buffer(m: Memory, buffer: u64) {
    for (to, at) in [
        (TO_READ_FIRST, READ_FIRST),
        (TO_WRITE_FIRST, WRITE_FIRST),
        (TO_READ_NEXT, READ_NEXT),
        (TO_WRITE_NEXT, WRITE_NEXT),
        (TO_READ_COUNT, READ_COUNT),
        (TO_WRITE_COUNT, WRITE_COUNT),
    ] {
        m.set(buffer + to, buffer + at);
    }
    for at in [WRITE_FIRST, WRITE_NEXT, READ_FIRST, READ_NEXT, READ_COUNT] {
        m.set(buffer + at, 0u64); /* the last one: both counts */
    }
}

/// One call of the game to an import.
#[derive(Clone, Copy)]
struct Call {
    thread: *mut c_void,
    m: Machine,
    memory: Memory,
    host: Host,
}
impl Call {
    /// The integer arguments, from the first.
    fn a(&self) -> u64 {
        self.m.general(RCX)
    }
    fn b(&self) -> u64 {
        self.m.general(RDX)
    }
    fn c(&self) -> u64 {
        self.m.general(R8)
    }
    /// The one at `i` on the stack, from the fifth.
    fn stacked(&self, i: u64) -> u64 {
        self.memory.get(self.m.stack() + 0x20 + 8 * i)
    }
    fn answer(&self, value: u64) {
        self.m.set_general(RAX, value)
    }
    fn answer_int(&self, value: i32) {
        self.answer(u64::from(value as u32))
    }
    fn int(&self, at: u64) -> i32 {
        self.memory.get(at)
    }
    fn long(&self, at: u64) -> u64 {
        self.memory.get(at)
    }

    fn unsupported(&self, what: &CStr) -> ! {
        // SAFETY: the host's function, for this call. It does not return.
        unsafe { (self.host.unsupported)(self.thread, self.m.cpu(), what.as_ptr()) };
        std::process::abort()
    }
    fn log(&self, text: &CStr) {
        // SAFETY: the same.
        unsafe { (self.host.log)(self.thread, text.as_ptr()) }
    }
    fn call(&self, function: u64, arguments: &[u64]) -> Flow<u64> {
        let mut result = 0;
        // SAFETY: the same; a function that the game itself would call here.
        let went = unsafe { (self.host.call)(self.thread, self.m.cpu(), function, arguments.as_ptr(), arguments.len() as i32, &mut result) };
        if went != 0 { Ok(result) } else { Err(Left) }
    }
    fn method(&self, object: u64, slot: u64) -> u64 {
        self.long(self.long(object) + 8 * slot)
    }
    /// A virtual function of a buffer.
    fn ask(&self, buffer: u64, slot: u64, arguments: &[u64]) -> Flow<u64> {
        let mut all = [buffer; 5];
        all[1..=arguments.len()].copy_from_slice(arguments);
        self.call(self.method(buffer, slot), &all[..=arguments.len()])
    }

    /* ---- the state of a stream; `ios` is its virtual base */

    fn base(&self, stream: u64) -> u64 {
        stream.wrapping_add_signed(self.int(self.long(stream) + 4).into())
    }
    fn good(&self, ios: u64) -> bool {
        self.int(ios + STATE) == 0
    }
    fn failed(&self, ios: u64) -> bool {
        self.int(ios + STATE) & (BAD | FAIL) != 0
    }
    fn buffer(&self, ios: u64) -> u64 {
        self.long(ios + BUFFER)
    }
    fn add_state(&self, ios: u64, state: i32) {
        if state != 0 {
            self.set_state(ios, self.int(ios + STATE) | state)
        }
    }
    fn set_state(&self, ios: u64, state: i32) {
        let state = if self.buffer(ios) != 0 { state } else { state | BAD } & STATES;
        self.memory.set(ios + STATE, state);
        if state & self.int(ios + EXCEPTIONS) != 0 {
            self.unsupported(c"ios_base::failure (stream exceptions enabled)")
        }
    }
    /// `basic_ios::init`
    fn open(&self, ios: u64, buffer: u64, standard: bool) {
        start_ios(self.memory, ios);
        self.memory.set(ios + BUFFER, buffer);
        self.memory.set(ios + TIE, 0u64);
        self.memory.set(ios + FILL, b' ');
        if buffer == 0 {
            self.add_state(ios, BAD);
        }
        if standard {
            self.unsupported(c"basic_ios::init for a standard stream")
        }
    }
    fn tell_callbacks(&self, ios: u64, event: u64) -> Flow {
        let mut node = self.long(ios + CALLBACKS);
        while node != 0 {
            self.call(self.long(node + 16), &[event, ios, self.memory.get::<u32>(node + 8).into()])?;
            node = self.long(node);
        }
        Ok(())
    }
    fn close(&self, ios: u64) -> Flow {
        if self.long(ios + STANDARD) != 0 {
            self.unsupported(c"ios_base destructor of a standard stream")
        }
        if self.long(ios + CALLBACKS) != 0 || self.long(ios + WORDS) != 0 {
            self.tell_callbacks(ios, 0)?;
            self.log(c"ios_base with callbacks or iword/pword storage destroyed: the nodes stay allocated");
            self.memory.set(ios + CALLBACKS, 0u64);
            self.memory.set(ios + WORDS, 0u64);
        }
        self.drop_locale(self.long(ios + LOCALE));
        self.memory.set(ios + LOCALE, 0u64);
        Ok(())
    }

    /* ---- locales */

    /// `delete` of what `new_locale` gave.
    fn drop_locale(&self, locale: u64) {
        if locale == 0 {
            return;
        }
        let what = self.long(locale + LOCALE_POINTER);
        if what != 0 && give(what) && what != own(CLASSIC) {
            self.log(c"a locale implementation reached zero references (not freed: none but the classic exists)");
        }
        // SAFETY: from `new_locale`; the game never frees one itself.
        drop(unsafe { Box::from_raw(locale as *mut [u64; 2]) });
    }
    fn copy_locale(&self, to: u64, from: u64) {
        let what = self.long(from + LOCALE_POINTER);
        take(what);
        self.memory.set(to, 0u64);
        self.memory.set(to + LOCALE_POINTER, what);
    }

    /* ---- buffers: what is there, or a virtual function */

    fn available(&self, buffer: u64, next: u64, count: u64) -> i32 {
        if self.long(self.long(buffer + next)) != 0 { self.int(self.long(buffer + count)) } else { 0 }
    }
    fn readable(&self, buffer: u64) -> i32 {
        self.available(buffer, TO_READ_NEXT, TO_READ_COUNT)
    }
    fn writable(&self, buffer: u64) -> i32 {
        self.available(buffer, TO_WRITE_NEXT, TO_WRITE_COUNT)
    }
    /// Goes on by `n`; gives where it was.
    fn advance(&self, buffer: u64, next: u64, count: u64, n: i32) -> u64 {
        let (next, count) = (self.long(buffer + next), self.long(buffer + count));
        let at = self.long(next);
        self.memory.set(count, self.int(count).wrapping_sub(n));
        self.memory.set(next, at.wrapping_add_signed(n.into()));
        at
    }
    fn byte(&self, at: u64) -> i32 {
        self.memory.get::<u8>(at).into()
    }
    /// The next character, which stays: `sgetc`.
    fn peek(&self, buffer: u64) -> Flow<i32> {
        if self.readable(buffer) > 0 {
            return Ok(self.byte(self.long(self.long(buffer + TO_READ_NEXT))));
        }
        self.ask(buffer, UNDERFLOW, &[]).map(|c| c as i32)
    }
    /// The next character, which goes: `sbumpc`.
    fn read(&self, buffer: u64) -> Flow<i32> {
        if self.readable(buffer) > 0 {
            return Ok(self.byte(self.advance(buffer, TO_READ_NEXT, TO_READ_COUNT, 1)));
        }
        self.ask(buffer, UFLOW, &[]).map(|c| c as i32)
    }
    /// The one after the next: `snextc`.
    fn skip(&self, buffer: u64) -> Flow<i32> {
        if self.readable(buffer) > 1 {
            return Ok(self.byte(self.advance(buffer, TO_READ_NEXT, TO_READ_COUNT, 1) + 1));
        }
        match self.read(buffer)? {
            END => Ok(END),
            _ => self.peek(buffer),
        }
    }
    fn write(&self, buffer: u64, c: u8) -> Flow<i32> {
        if self.writable(buffer) > 0 {
            self.memory.set(self.advance(buffer, TO_WRITE_NEXT, TO_WRITE_COUNT, 1), c);
            return Ok(c.into());
        }
        self.ask(buffer, OVERFLOW, &[c.into()]).map(|c| c as i32)
    }
    /// Whether all of them went.
    fn write_all(&self, buffer: u64, text: impl IntoIterator<Item = u8>) -> Flow<bool> {
        let mut good = true;
        for c in text {
            good &= self.write(buffer, c)? != END;
        }
        Ok(good)
    }
    fn hold(&self, buffer: u64, slot: u64) -> Flow {
        /// Those that are known, by their address: the game asks for each character that it writes.
        static KNOWN: LazyLock<Mutex<HashMap<u64, bool>>> = LazyLock::new(Mutex::default);
        if buffer == 0 {
            return Ok(());
        }
        let function = self.method(buffer, slot);
        let nothing = {
            let mut known = KNOWN.lock().unwrap_or_else(PoisonError::into_inner);
            // SAFETY: the host's function; it only looks at the code there.
            *known.entry(function).or_insert_with(|| unsafe { (self.host.does_nothing)(function) } != 0)
        };
        if nothing { Ok(()) } else { self.call(function, &[buffer]).map(|_| ()) }
    }

    /* ---- what surrounds each use of a stream: the buffer's lock, the state, the stream that is tied to it */

    fn sync(&self, ios: u64) -> Flow {
        if self.ask(self.buffer(ios), SYNC, &[])? as i32 == -1 {
            self.add_state(ios, BAD);
        }
        Ok(())
    }
    /// `basic_ostream::_Osfx`
    fn after_output(&self, stream: u64) -> Flow {
        let ios = self.base(stream);
        if self.good(ios) && self.int(ios + FLAGS) & UNIT_BUFFER != 0 { self.sync(ios) } else { Ok(()) }
    }
    fn begin_output(&self, stream: u64) -> Flow<bool> {
        let ios = self.base(stream);
        self.hold(self.buffer(ios), LOCK)?;
        if !self.good(ios) {
            return Ok(false);
        }
        let tie = self.long(ios + TIE);
        if tie != 0 && tie != stream {
            self.flush(tie)?;
        }
        Ok(self.good(ios))
    }
    fn end_output(&self, stream: u64) -> Flow {
        self.after_output(stream)?;
        self.hold(self.buffer(self.base(stream)), UNLOCK)
    }
    fn flush(&self, stream: u64) -> Flow {
        let ios = self.base(stream);
        if self.buffer(ios) == 0 {
            return Ok(());
        }
        if self.begin_output(stream)? {
            self.sync(ios)?;
        }
        self.end_output(stream)
    }
    /// One output: `write` gives the state to add. The answer is the stream.
    fn output(&self, stream: u64, write: impl FnOnce(u64, bool) -> Flow<i32>) -> Flow {
        let ios = self.base(stream);
        let ready = self.begin_output(stream)?;
        self.add_state(ios, write(ios, ready)?);
        self.end_output(stream)?;
        self.answer(stream);
        Ok(())
    }
    /// `basic_istream::_Ipfx`
    fn before_input(&self, stream: u64, keep_spaces: bool) -> Flow<bool> {
        let ios = self.base(stream);
        if !self.good(ios) {
            self.add_state(ios, FAIL);
            return Ok(false);
        }
        let tie = self.long(ios + TIE);
        if tie != 0 {
            self.flush(tie)?;
        }
        if !keep_spaces && self.int(ios + FLAGS) & SKIP_SPACES != 0 {
            let buffer = self.buffer(ios);
            let mut c = self.peek(buffer)?;
            while matches!(c, 0x20 | 9..=13) {
                c = self.skip(buffer)?;
            }
            if c == END {
                self.add_state(ios, EOF_BIT | FAIL);
            }
        }
        Ok(self.good(ios))
    }
    /// One input: `read` gives the state to add and the answer.
    fn input(&self, stream: u64, keep_spaces: bool, read: impl FnOnce(u64, bool) -> Flow<(i32, u64)>) -> Flow {
        let ios = self.base(stream);
        self.hold(self.buffer(ios), LOCK)?;
        let ready = self.before_input(stream, keep_spaces)?;
        let (state, answer) = read(ios, ready)?;
        self.add_state(ios, state);
        self.hold(self.buffer(ios), UNLOCK)?;
        self.answer(answer);
        Ok(())
    }

    /* ---- numbers */

    /// `num_put`: the number as `sprintf_s` writes it, and the fill where the flags want it. Gives the state to add.
    fn put_number(&self, ios: u64, hexadecimal: bool, format_text: &[u8], arguments: &[u64]) -> Flow<i32> {
        let mut text = Vec::new();
        // SAFETY: a format that asks for these arguments, made just below.
        unsafe { format(0x4, format_text.as_ptr(), arguments.as_ptr() as u64, c"sprintf_s", &mut |part| text.extend_from_slice(part)) };
        // The host may leave the call below by a jump: then this memory stays, and nothing has to be cleaned up.
        let mut text = ManuallyDrop::new(text);
        let mut prefix = usize::from(matches!(text.first(), Some(b'+' | b'-')));
        if hexadecimal && matches!(text.get(prefix..prefix + 2), Some(b"0x" | b"0X")) {
            prefix += 2;
        }
        let (buffer, fill) = (self.buffer(ios), self.memory.get::<u8>(ios + FILL));
        let width = usize::try_from(self.long(ios + WIDTH) as i64).unwrap_or(0);
        let missing = width.saturating_sub(text.len());
        let [before, between, after] = match self.int(ios + FLAGS) & ADJUST {
            LEFT => [0, 0, missing],
            INTERNAL => [0, missing, 0],
            _ => [missing, 0, 0],
        };
        let fill = |n| std::iter::repeat_n(fill, n);
        let (sign, digits) = text.split_at(prefix);
        let mut good = self.write_all(buffer, fill(before).chain(sign.iter().copied()))?;
        good &= self.write_all(buffer, fill(between).chain(digits.iter().copied()))?;
        self.memory.set(ios + WIDTH, 0u64);
        good &= self.write_all(buffer, fill(after))?;
        // SAFETY: not used again.
        unsafe { ManuallyDrop::drop(&mut text) };
        Ok(if good { 0 } else { BAD })
    }
    /// `length`: that of the argument, and the letter for a decimal one.
    fn put_integer(&self, stream: u64, value: u64, length: &str, decimal: char) -> Flow {
        self.output(stream, |ios, ready| {
            if !ready {
                return Ok(0);
            }
            let flags = self.int(ios + FLAGS);
            let kind = match flags & BASE {
                OCTAL => 'o',
                HEXADECIMAL if flags & UPPER != 0 => 'X',
                HEXADECIMAL => 'x',
                _ => decimal,
            };
            let text = Format::new(flags, SHOW_BASE).and(length).end(kind);
            self.put_number(ios, flags & BASE == HEXADECIMAL, &text, &[value])
        })
    }
    fn put_float(&self, stream: u64, value: f64) -> Flow {
        self.output(stream, |ios, ready| {
            if !ready {
                return Ok(0);
            }
            let flags = self.int(ios + FLAGS);
            let kind = flags & HEXADECIMAL_FLOAT;
            let letter = match kind {
                FIXED => 'f',
                SCIENTIFIC => 'e',
                HEXADECIMAL_FLOAT => 'a',
                _ => 'g',
            };
            let precision = if kind == HEXADECIMAL_FLOAT { u32::MAX } else { self.memory.get::<u32>(ios + PRECISION) };
            let point = if value.is_finite() { SHOW_POINT } else { 0 };
            let text = Format::new(flags, point).and(".*").end(if flags & UPPER != 0 { letter.to_ascii_uppercase() } else { letter });
            self.put_number(ios, kind == HEXADECIMAL_FLOAT, &text, &[precision.into(), value.to_bits()])
        })
    }
    /// An `int` as `num_get` reads a `long`: the number (as near as there is one) and the state to add.
    fn get_integer(&self, ios: u64) -> Flow<(i32, i32)> {
        let buffer = self.buffer(ios);
        let mut c = self.peek(buffer)?;
        let next = || {
            self.read(buffer)?;
            self.peek(buffer)
        };
        let is = |c: i32, what: [u8; 2]| what.map(i32::from).contains(&c);
        let negative = c == i32::from(b'-');
        if is(c, *b"+-") {
            c = next()?;
        }
        let mut base = match self.int(ios + FLAGS) & BASE {
            OCTAL => Some(8),
            HEXADECIMAL => Some(16),
            0 => None,
            _ => Some(10),
        };
        let mut seen = false;
        if c == i32::from(b'0') {
            seen = true;
            c = next()?;
            if is(c, *b"xX") && base.is_none_or(|b| b == 16) {
                (base, seen) = (Some(16), false);
                c = next()?;
            } else {
                base = base.or(Some(8));
            }
        }
        let base = base.unwrap_or(10);
        let (mut value, limit) = (0u64, if negative { 1 << 31 } else { (1 << 31) - 1 });
        while let Some(digit) = u8::try_from(c).ok().and_then(|c| char::from(c).to_digit(base)) {
            value = value.saturating_mul(base.into()).saturating_add(digit.into());
            seen = true;
            c = next()?;
        }
        let state = if seen && value <= limit { 0 } else { FAIL } | if c == END { EOF_BIT } else { 0 };
        let value = if seen { value.min(limit) as i64 } else { 0 };
        Ok((if negative { -value } else { value } as i32, state))
    }
}
/// The format for one number: at most `%+#I64X`, `%+#.*A`.
struct Format([u8; 8], usize);
impl Format {
    fn new(flags: i32, other: i32) -> Self {
        let start = Self([0; 8], 0).and("%").and(if flags & SHOW_SIGN != 0 { "+" } else { "" });
        start.and(if flags & other != 0 { "#" } else { "" })
    }
    fn and(mut self, more: &str) -> Self {
        self.0[self.1..][..more.len()].copy_from_slice(more.as_bytes());
        self.1 += more.len();
        self
    }
    fn end(self, kind: char) -> [u8; 8] {
        self.and(kind.encode_utf8(&mut [0])).0
    }
}

/// The imports. A body is for one call of the game, and ends early (`?`) when an exception passes.
macro_rules! imports {
    ($($(#[$doc:meta])* $name:ident($c:ident) $body:block)*) => {$(
        $(#[$doc])*
        ///
        /// # Safety
        /// The thread's own state, with the arguments that the import takes.
        unsafe extern "C" fn $name(thread: *mut c_void, cpu: *mut Cpu) {
            fn serve($c: Call) -> Flow {
                $body
                Ok(())
            }
            // SAFETY: the caller's.
            let m = unsafe { Machine::new(cpu) };
            let Some(host) = HOST.get() else { return };
            /* an exception that passes: there is nothing to answer */
            _ = serve(Call { thread, m, memory: m.memory, host: *host });
        }
    )*};
}
imports! {
    nothing(_c) {}
    zero(c) { c.answer(0); }
    one(c) { c.answer(1); }
    end(c) { c.answer_int(END); }
    this(c) { c.answer(c.a()); }

    ios_not(c) { c.answer(c.failed(c.a()).into()); }
    ios_bool(c) { c.answer((!c.failed(c.a())).into()); }
    ios_good(c) { c.answer(c.good(c.a()).into()); }
    ios_flags(c) { c.answer_int(c.int(c.a() + FLAGS)); }
    ios_width(c) { c.answer(c.long(c.a() + WIDTH)); }
    ios_set_width(c) {
        c.answer(c.long(c.a() + WIDTH));
        c.memory.set(c.a() + WIDTH, c.b());
    }
    /// The answer: the locale before.
    ios_imbue(c) {
        let (ios, before) = (c.a(), c.b());
        let (mine, new) = (c.long(ios + LOCALE), c.long(c.c() + LOCALE_POINTER));
        c.copy_locale(before, mine);
        let old = c.long(mine + LOCALE_POINTER);
        if new != old {
            take(new);
            c.memory.set(mine + LOCALE_POINTER, new);
            if old != 0 {
                give(old);
            }
        }
        c.tell_callbacks(ios, 1)?;
        c.answer(before);
    }
    ios_make(c) {
        make_ios(c.memory, c.a());
        c.answer(c.a());
    }
    ios_end(c) { c.close(c.a())?; }
    ios_add_state(c) { c.set_state(c.a(), c.int(c.a() + STATE) | c.b() as i32); }
    ios_widen(c) { c.answer(c.b() & 0xff); }

    buffer_make(c) {
        let buffer = c.a();
        c.memory.set(buffer, own(BUFFER_TABLE));
        c.memory.set(buffer + BUFFER_LOCALE, new_locale());
        start_buffer(c.memory, buffer);
        c.answer(buffer);
    }
    buffer_end(c) {
        c.drop_locale(c.long(c.a() + BUFFER_LOCALE));
        c.memory.set(c.a() + BUFFER_LOCALE, 0u64);
    }
    buffer_start(c) { start_buffer(c.memory, c.a()); }
    buffer_locale(c) {
        c.copy_locale(c.b(), c.long(c.a() + BUFFER_LOCALE));
        c.answer(c.b());
    }
    buffer_read_next(c) { c.answer(c.long(c.long(c.a() + TO_READ_NEXT))); }
    buffer_write_next(c) { c.answer(c.long(c.long(c.a() + TO_WRITE_NEXT))); }
    /// `_Pninc`
    buffer_take_write_next(c) { c.answer(c.advance(c.a(), TO_WRITE_NEXT, TO_WRITE_COUNT, 1)); }
    buffer_write(c) { c.answer_int(c.write(c.a(), c.b() as u8)?); }
    buffer_write_all(c) { c.answer(c.ask(c.a(), WRITE_MANY, &[c.b(), c.c()])?); }
    buffer_peek(c) { c.answer_int(c.peek(c.a())?); }
    buffer_read(c) { c.answer_int(c.read(c.a())?); }
    buffer_skip(c) { c.answer_int(c.skip(c.a())?); }
    /// The base's own `xsputn`.
    buffer_write_many(c) {
        let (buffer, mut from, count) = (c.a(), c.b(), c.c() as i64);
        let mut left = count;
        while left > 0 {
            let n = left.min(c.writable(buffer).into());
            if n > 0 {
                c.memory.copy(c.advance(buffer, TO_WRITE_NEXT, TO_WRITE_COUNT, n as i32), from, n as usize);
                from += n as u64;
                left -= n;
            } else {
                if c.ask(buffer, OVERFLOW, &[c.memory.get::<u8>(from).into()])? as i32 == END {
                    break;
                }
                from += 1;
                left -= 1;
            }
        }
        c.answer((count - left) as u64);
    }
    buffer_swap(c) {
        let (a, b) = (c.a(), c.b());
        if a != b {
            let read = |x: u64| {
                let through = |at| c.long(c.long(x + at));
                let counts = [TO_READ_COUNT, TO_WRITE_COUNT].map(|at| c.int(c.long(x + at)));
                ([TO_READ_FIRST, TO_READ_NEXT, TO_WRITE_FIRST, TO_WRITE_NEXT].map(through), counts, c.long(x + BUFFER_LOCALE))
            };
            let (was, is) = (read(a), read(b));
            for (x, (pointers, counts, locale)) in [(a, is), (b, was)] {
                for (at, value) in [TO_READ_FIRST, TO_READ_NEXT, TO_WRITE_FIRST, TO_WRITE_NEXT].into_iter().zip(pointers) {
                    c.memory.set(c.long(x + at), value);
                }
                for (at, value) in [TO_READ_COUNT, TO_WRITE_COUNT].into_iter().zip(counts) {
                    c.memory.set(c.long(x + at), value);
                }
                c.memory.set(x + BUFFER_LOCALE, locale);
            }
        }
    }

    /// The last argument of a constructor: whether to make the virtual base too.
    istream_make(c) {
        let (stream, bases) = (c.a(), c.m.general(R9) as i32 != 0);
        if bases {
            c.memory.set(stream, own(ISTREAM_BASES));
            make_ios(c.memory, stream + 0x10);
        }
        c.memory.set(stream + 8, 0u64);
        c.open(c.base(stream), c.b(), c.c() & 0xff != 0);
        c.answer(stream);
    }
    istream_before(c) { c.answer(c.before_input(c.a(), c.b() & 0xff != 0)?.into()); }
    /// The number of characters of the last input is after the pointer to the virtual base's place.
    istream_get(c) {
        let stream = c.a();
        c.memory.set(stream + 8, 0u64);
        c.input(stream, true, |ios, ready| {
            let got = if ready { c.peek(c.buffer(ios))? } else { END };
            if got != END {
                c.read(c.buffer(ios))?;
                c.memory.set(stream + 8, 1u64);
            }
            Ok((if ready && got == END { EOF_BIT | FAIL } else { 0 }, (got as u32).into()))
        })?;
    }
    istream_peek(c) {
        c.memory.set(c.a() + 8, 0u64);
        c.input(c.a(), true, |ios, ready| {
            let got = if ready { c.peek(c.buffer(ios))? } else { END };
            Ok((if ready && got == END { EOF_BIT } else { 0 }, (got as u32).into()))
        })?;
    }
    istream_int(c) {
        let (stream, to) = (c.a(), c.b());
        c.input(stream, false, |ios, ready| {
            let (value, state) = if ready { c.get_integer(ios)? } else { (c.int(to), 0) };
            c.memory.set(to, value);
            Ok((state, stream))
        })?;
    }
    /// All but the buffers.
    istream_swap(c) {
        let (a, b) = (c.a(), c.b());
        let swap = |x: u64, y: u64| {
            let (was, is) = (c.long(x), c.long(y));
            c.memory.set(x, is);
            c.memory.set(y, was);
        };
        let (x, y) = (c.base(a), c.base(b));
        if x != y {
            for at in [STATE, PRECISION, WIDTH, WORDS, CALLBACKS, LOCALE, TIE] {
                swap(x + at, y + at); /* the state, and what throws */
            }
            let (flags, more) = (c.int(x + FLAGS), c.int(y + FLAGS));
            c.memory.set(x + FLAGS, more);
            c.memory.set(y + FLAGS, flags);
            let (fill, other) = (c.memory.get::<u8>(x + FILL), c.memory.get::<u8>(y + FILL));
            c.memory.set(x + FILL, other);
            c.memory.set(y + FILL, fill);
        }
        swap(a + 8, b + 8);
    }

    ostream_make(c) {
        let (stream, bases) = (c.a(), c.m.general(R9) as i32 != 0);
        if bases {
            c.memory.set(stream, own(OSTREAM_BASES));
            make_ios(c.memory, stream + 8);
        }
        c.open(c.base(stream), c.b(), c.c() & 0xff != 0);
        c.answer(stream);
    }
    ostream_after(c) { c.after_output(c.a())?; }
    ostream_write(c) {
        let (text, count) = (c.b(), c.c());
        c.output(c.a(), |ios, ready| {
            let good = ready && ((count as i64) <= 0 || c.ask(c.buffer(ios), WRITE_MANY, &[text, count])? == count);
            Ok(if good { 0 } else { BAD })
        })?;
    }
    ostream_put(c) {
        let what = c.b() as u8;
        c.output(c.a(), |ios, ready| Ok(if ready && c.write(c.buffer(ios), what)? != END { 0 } else { BAD }))?;
    }
    ostream_int(c) { c.put_integer(c.a(), i64::from(c.b() as i32) as u64, "l", 'd')?; }
    ostream_long(c) { c.put_integer(c.a(), c.b(), "I64", 'd')?; }
    ostream_unsigned(c) { c.put_integer(c.a(), c.b(), "I64", 'u')?; }
    ostream_float(c) { c.put_float(c.a(), f32::from_bits(c.m.vector(1) as u32).into())?; }
    ostream_double(c) { c.put_float(c.a(), f64::from_bits(c.m.vector(1) as u64))?; }
    /// All that is left in another buffer.
    ostream_buffer(c) {
        let from = c.b();
        c.output(c.a(), |ios, ready| {
            let (mut state, mut any) = (0, false);
            if ready && from != 0 {
                let mut next = c.peek(from)?;
                while next != END {
                    if c.write(c.buffer(ios), next as u8)? == END {
                        state = BAD;
                        break;
                    }
                    any = true;
                    next = c.skip(from)?;
                }
            }
            c.memory.set(ios + WIDTH, 0u64);
            Ok(match from {
                0 => BAD,
                _ if any => state,
                _ => state | FAIL,
            })
        })?;
    }
    /// The answer has 3 parts: an offset, the C library's place, and the state between two characters.
    ostream_place(c) {
        let (stream, to) = (c.a(), c.b());
        c.output(stream, |ios, _| {
            if c.failed(ios) { no_place(&c, to) } else { c.ask(c.buffer(ios), SEEK, &[to, 0, 1, 2])?; }
            Ok(0)
        })?;
        c.answer(to);
    }
    iostream_make(c) {
        let stream = c.a();
        if c.c() as i32 != 0 {
            c.memory.set(stream, own(IOSTREAM_BASES));
            c.memory.set(stream + 0x10, own(OSTREAM_BASES));
            make_ios(c.memory, stream + 0x18);
        }
        c.memory.set(stream + 8, 0u64);
        c.open(c.base(stream), c.b(), false);
        c.answer(stream);
    }

    locale_classic(c) { c.answer(own(CLASSIC_LOCALE)); }
    locale_global(c) { c.answer(own(CLASSIC)); }
    locale_init(c) {
        if c.a() & 0xff != 0 {
            take(own(CLASSIC));
        }
        c.answer(own(CLASSIC));
    }
    /// The number of a kind of facet, given at its first use.
    locale_id(c) {
        static LAST: Mutex<u64> = Mutex::new(64);
        let mut last = LAST.lock().unwrap_or_else(PoisonError::into_inner);
        if c.long(c.a()) == 0 {
            *last += 1;
            c.memory.set(c.a(), *last);
        }
        c.answer(c.long(c.a()));
    }
    lock_take(c) {
        let kind = c.b() as u32;
        c.memory.set(c.a(), kind);
        // SAFETY: a static; the same thread gives it back, in `lock_give`.
        unsafe { LOCKS[kind as usize & 7].lock() };
        c.answer(c.a());
    }
    // SAFETY: the object is `lock_take`'s, on the same thread.
    lock_give(c) { unsafe { LOCKS[c.int(c.a()) as usize & 7].unlock() }; }
    facet_take(c) { take(c.a()); }
    /// The answer: what to delete.
    facet_give(c) { c.answer(if give(c.a()) { c.a() } else { 0 }); }
    facet_delete(c) {
        if c.b() & 1 != 0 && c.a() != own(CLASSIC) {
            // SAFETY: from `codecvt_get`: the only objects with this function in their table.
            drop(unsafe { Box::from_raw(c.a() as *mut [u64; 2]) });
        }
        c.answer(c.a());
    }
    /// `_Getcat`: makes the facet if there is none, and tells its category.
    codecvt_get(c) {
        let to = c.a();
        if to != 0 && c.long(to) == 0 {
            c.memory.set(to, Box::into_raw(Box::new([own(CODECVT_TABLE), 0])) as u64);
        }
        c.answer(2);
    }
    codecvt_always(c) {
        let mine = c.long(c.a()) == own(CODECVT_TABLE);
        c.answer(if mine { 1 } else { c.call(c.method(c.a(), 3), &[c.a()])? & 0xff });
    }
    /// Nothing to convert: (this, state, from, its end, where it stopped, to, its end, where that stopped).
    codecvt_convert(c) {
        c.memory.set(c.stacked(0), c.c());
        c.memory.set(c.stacked(3), c.stacked(1));
        c.answer(3);
    }
    codecvt_finish(c) {
        c.memory.set(c.stacked(0), c.c());
        c.answer(3);
    }
    codecvt_length(c) { c.answer(c.m.general(R9).wrapping_sub(c.c()).min(c.stacked(0))); }

    /// `std::cerr` has no buffer: each character goes at once.
    error_write(c) {
        let what = c.b() as i32;
        if what != END {
            c.write_error(&[what as u8]);
        }
        c.answer_int(if what == END { 0 } else { what });
    }
    error_write_many(c) {
        let count = c.c();
        if count as i64 > 0 {
            // SAFETY: that many characters of the game.
            c.write_error(unsafe { std::slice::from_raw_parts(c.b() as *const u8, count as usize) });
        }
        c.answer(count);
    }
    seek_nowhere(c) {
        no_place(&c, c.b());
        c.answer(c.b());
    }
}
impl Call {
    fn write_error(&self, bytes: &[u8]) {
        // SAFETY: the host's function.
        unsafe { (self.host.standard_error)(bytes.as_ptr().cast(), bytes.len()) }
    }
}
fn no_place(c: &Call, to: u64) {
    c.memory.set(to, -1i64 as u64);
    c.memory.set(to + 8, 0u64);
    c.memory.set(to + 16, 0u64);
}
/// `std::_Lockit`: one for each of the library's kinds.
static LOCKS: LazyLock<[Recursive; 8]> = LazyLock::new(|| std::array::from_fn(|_| Recursive::new()));

macro_rules! of_char {
    ($before:literal, $class:literal, $after:literal) => {
        concat!($before, "?$", $class, "@DU?$char_traits@D@std@@@std@@", $after)
    };
}
const IMPORTS: &[(&str, Adapter)] = &[
    ("??7ios_base@std@@QEBA_NXZ", ios_not),
    ("??Bios_base@std@@QEBA_NXZ", ios_bool),
    ("?good@ios_base@std@@QEBA_NXZ", ios_good),
    ("?flags@ios_base@std@@QEBAHXZ", ios_flags),
    ("?width@ios_base@std@@QEBA_JXZ", ios_width),
    ("?width@ios_base@std@@QEAA_J_J@Z", ios_set_width),
    ("?imbue@ios_base@std@@QEAA?AVlocale@2@AEBV32@@Z", ios_imbue),
    (of_char!("??0", "basic_ios", "IEAA@XZ"), ios_make),
    (of_char!("??1", "basic_ios", "UEAA@XZ"), ios_end),
    (of_char!("?setstate@", "basic_ios", "QEAAXH_N@Z"), ios_add_state),
    (of_char!("?widen@", "basic_ios", "QEBADD@Z"), ios_widen),
    (of_char!("??0", "basic_streambuf", "IEAA@XZ"), buffer_make),
    (of_char!("??1", "basic_streambuf", "UEAA@XZ"), buffer_end),
    (of_char!("?_Init@", "basic_streambuf", "IEAAXXZ"), buffer_start),
    (of_char!("?getloc@", "basic_streambuf", "QEBA?AVlocale@2@XZ"), buffer_locale),
    (of_char!("?gptr@", "basic_streambuf", "IEBAPEADXZ"), buffer_read_next),
    (of_char!("?pptr@", "basic_streambuf", "IEBAPEADXZ"), buffer_write_next),
    (of_char!("?_Pninc@", "basic_streambuf", "IEAAPEADXZ"), buffer_take_write_next),
    (of_char!("?_Lock@", "basic_streambuf", "UEAAXXZ"), nothing),
    (of_char!("?_Unlock@", "basic_streambuf", "UEAAXXZ"), nothing),
    (of_char!("?imbue@", "basic_streambuf", "MEAAXAEBVlocale@2@@Z"), nothing),
    (of_char!("?sputc@", "basic_streambuf", "QEAAHD@Z"), buffer_write),
    (of_char!("?sputn@", "basic_streambuf", "QEAA_JPEBD_J@Z"), buffer_write_all),
    (of_char!("?sgetc@", "basic_streambuf", "QEAAHXZ"), buffer_peek),
    (of_char!("?sbumpc@", "basic_streambuf", "QEAAHXZ"), buffer_read),
    (of_char!("?snextc@", "basic_streambuf", "QEAAHXZ"), buffer_skip),
    (of_char!("?xsputn@", "basic_streambuf", "MEAA_JPEBD_J@Z"), buffer_write_many),
    (of_char!("?swap@", "basic_streambuf", "IEAAXAEAV12@@Z"), buffer_swap),
    (of_char!("??0", "basic_istream", "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z"), istream_make),
    (of_char!("??1", "basic_istream", "UEAA@XZ"), nothing),
    (of_char!("?_Ipfx@", "basic_istream", "QEAA_N_N@Z"), istream_before),
    (of_char!("?get@", "basic_istream", "QEAAHXZ"), istream_get),
    (of_char!("?peek@", "basic_istream", "QEAAHXZ"), istream_peek),
    (of_char!("??5", "basic_istream", "QEAAAEAV01@AEAH@Z"), istream_int),
    (of_char!("?swap@", "basic_istream", "IEAAXAEAV12@@Z"), istream_swap),
    (of_char!("??0", "basic_ostream", "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z"), ostream_make),
    (of_char!("??1", "basic_ostream", "UEAA@XZ"), nothing),
    (of_char!("?_Osfx@", "basic_ostream", "QEAAXXZ"), ostream_after),
    (of_char!("?write@", "basic_ostream", "QEAAAEAV12@PEBD_J@Z"), ostream_write),
    (of_char!("?put@", "basic_ostream", "QEAAAEAV12@D@Z"), ostream_put),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@H@Z"), ostream_int),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@_J@Z"), ostream_long),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@_K@Z"), ostream_unsigned),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@M@Z"), ostream_float),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@N@Z"), ostream_double),
    (of_char!("??6", "basic_ostream", "QEAAAEAV01@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z"), ostream_buffer),
    (of_char!("?tellp@", "basic_ostream", "QEAA?AV?$fpos@U_Mbstatet@@@2@XZ"), ostream_place),
    (of_char!("??0", "basic_iostream", "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z"), iostream_make),
    (of_char!("??1", "basic_iostream", "UEAA@XZ"), nothing),
    ("?classic@locale@std@@SAAEBV12@XZ", locale_classic),
    ("?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ", locale_global),
    ("?_Init@locale@std@@CAPEAV_Locimp@12@_N@Z", locale_init),
    ("??Bid@locale@std@@QEAA_KXZ", locale_id),
    ("??0_Lockit@std@@QEAA@H@Z", lock_take),
    ("??1_Lockit@std@@QEAA@XZ", lock_give),
    ("?_Incref@facet@locale@std@@UEAAXXZ", facet_take),
    ("?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ", facet_give),
    ("?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", codecvt_get),
    ("?always_noconv@codecvt_base@std@@QEBA_NXZ", codecvt_always),
    ("?in@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEBD1AEAPEBDPEAD3AEAPEAD@Z", codecvt_convert),
    ("?out@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEBD1AEAPEBDPEAD3AEAPEAD@Z", codecvt_convert),
    ("?unshift@?$codecvt@DDU_Mbstatet@@@std@@QEBAHAEAU_Mbstatet@@PEAD1AEAPEAD@Z", codecvt_finish),
];
/// The library's objects that the game uses by their address.
const OBJECTS: &[(&str, u64)] = &[
    ("?id@?$codecvt@DDU_Mbstatet@@@std@@2V0locale@2@A", CODECVT_ID),
    ("?id@?$codecvt@_WDU_Mbstatet@@@std@@2V0locale@2@A", WIDE_CODECVT_ID),
    ("?_BADOFF@std@@3_JB", BAD_OFFSET),
    ("?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", ERROR),
];

/// Fills in the library's own objects.
fn make_objects(host: &Host) {
    // SAFETY: `OWN` and what is made here: ours, and nobody else has it yet.
    let m = unsafe { Memory::open() };
    let table = |at: u64, class: &str, functions: &[(&str, Adapter)]| {
        for (i, (name, function)) in functions.iter().enumerate() {
            let name = CString::new(format!("{class}::{name}")).unwrap_or_default();
            // SAFETY: the host's function.
            m.set(own(at + i as u64), unsafe { (host.host_function)(name.as_ptr(), *function) });
        }
    };
    const DELETE: &str = "`scalar deleting destructor'";
    let counted: [(&str, Adapter); 3] = [(DELETE, facet_delete), ("_Incref", facet_take), ("_Decref", facet_give)];
    table(LOCALE_TABLE, "locale::_Locimp", &counted);
    table(CODECVT_TABLE, "codecvt<char>", &counted);
    table(
        CODECVT_TABLE + 3,
        "codecvt<char>",
        &[
            ("do_always_noconv", one),
            ("do_max_length", one),
            ("do_encoding", one),
            ("do_in", codecvt_convert),
            ("do_out", codecvt_convert),
            ("do_unshift", codecvt_finish),
            ("do_length", codecvt_length),
        ],
    );
    table(IOS_TABLE, "basic_ios<char>", &[(DELETE, ios_end)]);
    let mut buffer: [(&str, Adapter); 15] = [
        (DELETE, buffer_end),
        ("_Lock", nothing),
        ("_Unlock", nothing),
        ("overflow", end),
        ("pbackfail", end),
        ("showmanyc", zero),
        ("underflow", end),
        ("uflow", end),
        ("xsgetn", zero),
        ("xsputn", buffer_write_many),
        ("seekoff", seek_nowhere),
        ("seekpos", seek_nowhere),
        ("setbuf", this),
        ("sync", zero),
        ("imbue", nothing),
    ];
    table(BUFFER_TABLE, "basic_streambuf<char>", &buffer);
    buffer[OVERFLOW as usize].1 = error_write;
    buffer[WRITE_MANY as usize].1 = error_write_many;
    table(ERROR_TABLE, "the standard error's streambuf", &buffer);
    for (at, place) in [(ISTREAM_BASES, 0x10), (OSTREAM_BASES, 0x08), (IOSTREAM_BASES, 0x18)] {
        m.set(own(at) + 4, place);
    }
    /* _Locimp: its table, its references, no facets, all categories, and at the end its name */
    m.set(own(CLASSIC), own(LOCALE_TABLE));
    m.set(own(CLASSIC) + 8, 2u32);
    m.set(own(CLASSIC) + 32, 0x3f);
    m.set(own(CLASSIC) + 40, own(NAME));
    m.set(own(NAME), b'C');
    m.set(own(CLASSIC_LOCALE) + LOCALE_POINTER, own(CLASSIC));
    m.set(own(BAD_OFFSET), -1i64 as u64);
    let (stream, ios, buffer) = (own(ERROR), own(ERROR + 1), own(ERROR_BUFFER));
    m.set(buffer, own(ERROR_TABLE));
    m.set(buffer + BUFFER_LOCALE, new_locale());
    start_buffer(m, buffer);
    m.set(stream, own(OSTREAM_BASES));
    make_ios(m, ios);
    start_ios(m, ios);
    m.set(ios + BUFFER, buffer);
    m.set(ios + FILL, b' ');
    m.set(ios + FLAGS, SKIP_SPACES | DECIMAL | UNIT_BUFFER);
}

/// The C functions of `guest_streams.h`.
mod ffi {
    use super::*;

    /// # Safety
    /// A host whose functions do what the header says.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_streams_init(host: *const Host) {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        if HOST.set(host).is_ok() {
            make_objects(&host)
        }
    }
    /// # Safety
    /// A string.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_streams_lookup(name: *const c_char) -> Option<Adapter> {
        // SAFETY: the caller's.
        let name = unsafe { CStr::from_ptr(name) }.to_bytes();
        IMPORTS.iter().find(|(n, _)| n.as_bytes() == name).map(|(_, function)| *function)
    }
    /// # Safety
    /// A string.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_streams_data(name: *const c_char) -> u64 {
        // SAFETY: the caller's.
        let name = unsafe { CStr::from_ptr(name) }.to_bytes();
        OBJECTS.iter().find(|(n, _)| n.as_bytes() == name).map_or(0, |(_, place)| own(*place))
    }
}
