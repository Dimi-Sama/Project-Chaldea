//! The game's files (`FILE`): the UCRT's object, its buffer and its text mode, over a descriptor of the host.
//!
//! The game's own `std::filebuf` reads the buffer and moves its place by itself (`_get_stream_buffer_pointers`): the first
//! 88 bytes are the UCRT's, and every function leaves them as the UCRT would.
use super::{super::sync::Recursive, *};
use error::*;
use std::{
    cell::UnsafeCell,
    ptr::{self, null_mut},
    sync::{
        LazyLock, Mutex,
        atomic::{AtomicU32, Ordering::Relaxed},
    },
};

const EOF: i32 = -1;
const SET: i32 = 0;
const CURRENT: i32 = 1;
const END: i32 = 2;
/* `File::flags` */
const READ: i32 = 0x1;
const WRITE: i32 = 0x2;
const UPDATE: i32 = 0x4;
const AT_END: i32 = 0x8;
const FAILED: i32 = 0x10;
const CTRL_Z: i32 = 0x20;
const OUR_BUFFER: i32 = 0x40;
const USER_BUFFER: i32 = 0x80;
const SETVBUF: i32 = 0x100;
const OF_STANDARD: i32 = 0x200;
const NO_BUFFER: i32 = 0x400;
const COMMIT: i32 = 0x800;
const ALLOCATED: i32 = 0x2000;
const BIG: i32 = OUR_BUFFER | USER_BUFFER;
/* `State::mode`, of the descriptor */
const ENDED: u32 = 0x2;
const LINE_FEED_FIRST: u32 = 0x4;
const APPEND: u32 = 0x20;
const DEVICE: u32 = 0x40;
const TEXT: u32 = 0x80;
const BUFFER: i32 = 4096;
const SMALL_BUFFER: i32 = 512;

/// `gstdio::Os`: a descriptor's functions.
#[repr(C)]
pub struct Os {
    read: unsafe extern "C" fn(isize, *mut c_void, usize) -> i64,
    write: unsafe extern "C" fn(isize, *const c_void, usize) -> i64,
    seek: unsafe extern "C" fn(isize, i64, i32) -> i64,
    pub(in crate::guest) close: unsafe extern "C" fn(isize) -> i32,
}
mod host {
    use super::*;
    #[cfg(windows)]
    unsafe extern "C" {
        fn _read(file: i32, to: *mut c_void, size: u32) -> i32;
        fn _write(file: i32, from: *const c_void, size: u32) -> i32;
        fn _lseeki64(file: i32, offset: i64, from: i32) -> i64;
        fn _close(file: i32) -> i32;
    }
    #[cfg(not(windows))]
    unsafe extern "C" {
        fn read(file: i32, to: *mut c_void, size: usize) -> isize;
        fn write(file: i32, from: *const c_void, size: usize) -> isize;
        fn lseek(file: i32, offset: i64, from: i32) -> i64;
        fn close(file: i32) -> i32;
    }
    /* SAFETY, for all: the caller's places and its descriptor */
    #[cfg(windows)]
    unsafe extern "C" fn get(file: isize, to: *mut c_void, size: usize) -> i64 {
        unsafe { _read(file as i32, to, size.min(i32::MAX as usize) as u32) }.into()
    }
    #[cfg(windows)]
    unsafe extern "C" fn put(file: isize, from: *const c_void, size: usize) -> i64 {
        unsafe { _write(file as i32, from, size.min(i32::MAX as usize) as u32) }.into()
    }
    /// A signal does not end it.
    #[cfg(not(windows))]
    fn again(call: impl Fn() -> isize) -> i64 {
        const INTERRUPTED: i32 = 4;
        loop {
            let n = call();
            if n >= 0 || crate::boot_files::host_errno() != INTERRUPTED {
                return n as i64;
            }
        }
    }
    #[cfg(not(windows))]
    unsafe extern "C" fn get(file: isize, to: *mut c_void, size: usize) -> i64 {
        again(|| unsafe { read(file as i32, to, size) })
    }
    #[cfg(not(windows))]
    unsafe extern "C" fn put(file: isize, from: *const c_void, size: usize) -> i64 {
        let mut done = 0;
        while done < size {
            match again(|| unsafe { write(file as i32, from.byte_add(done), size - done) }) {
                n @ 1.. => done += n as usize,
                0 => break,
                _ if done == 0 => return -1,
                _ => break,
            }
        }
        done as i64
    }
    unsafe extern "C" fn seek(file: isize, offset: i64, from: i32) -> i64 {
        #[cfg(windows)]
        return unsafe { _lseeki64(file as i32, offset, from) };
        #[cfg(not(windows))]
        unsafe {
            lseek(file as i32, offset, from)
        }
    }
    unsafe extern "C" fn end(file: isize) -> i32 {
        #[cfg(windows)]
        return unsafe { _close(file as i32) };
        #[cfg(not(windows))]
        unsafe {
            close(file as i32)
        }
    }
    pub static OS: Os = Os { read: get, write: put, seek, close: end };
}

/// `__crt_stdio_stream_data`
#[repr(C)]
struct File {
    next: *mut u8,
    base: *mut u8,
    /// What is left to read, or the room that is left to write.
    count: i32,
    flags: i32,
    file: i32,
    character: i32,
    size: i32,
    zero: i32,
    temporary: *mut c_char,
    lock: [u8; 40],
}
const _: () = assert!(size_of::<File>() == 88 && std::mem::offset_of!(File, temporary) == 40);
struct State {
    mode: u32,
    descriptor: isize,
    os: &'static Os,
    buffer: Vec<u8>,
}
#[repr(C)]
pub struct Stream {
    file: UnsafeCell<File>,
    /// Ours have this there.
    magic: AtomicU32,
    /// One of the three that are always open.
    standard: bool,
    state: UnsafeCell<State>,
    /// The buffer of one that has none.
    small: UnsafeCell<[u8; 4]>,
    lock: Recursive,
}
const MAGIC: u32 = u32::from_be_bytes(*b"FILE");
// SAFETY: `file`, `state` and `small` are for the thread that has the lock.
unsafe impl Send for Stream {}
// SAFETY: the same.
unsafe impl Sync for Stream {}

fn host_failed() {
    set_errno(ucrt_errno(crate::boot_files::host_errno()));
}
/// A stream with its lock taken. A pointer of the game's that is used here is good: that is what the calls ask for.
struct Held<'a> {
    stream: &'a Stream,
    f: &'a mut File,
    state: &'a mut State,
}
impl Drop for Held<'_> {
    fn drop(&mut self) {
        // SAFETY: taken in `Stream::hold`, by this thread.
        unsafe { self.stream.lock.unlock() }
    }
}
impl Stream {
    fn new(descriptor: isize, os: &'static Os, flags: i32, mode: u32, standard: bool) -> Self {
        #[rustfmt::skip]
        let file = File { next: null_mut(), base: null_mut(), count: 0, flags, file: descriptor as i32, character: 0, size: 0, zero: 0,
            temporary: null_mut(), lock: [0; 40] };
        Self {
            file: UnsafeCell::new(file),
            magic: AtomicU32::new(MAGIC),
            standard,
            state: UnsafeCell::new(State { mode, descriptor, os, buffer: Vec::new() }),
            small: UnsafeCell::new([0; 4]),
            lock: Recursive::new(),
        }
    }
    /// # Safety
    /// The stream is not closed meanwhile, and this function is not called again on this thread before the first is over.
    unsafe fn hold(&self) -> Held<'_> {
        // SAFETY: the caller's promise; the lock keeps the other threads out.
        unsafe {
            self.lock.lock();
            Held { stream: self, f: &mut *self.file.get(), state: &mut *self.state.get() }
        }
    }
    /// Its flags as they are now, without waiting for who has it.
    fn flags(&self) -> i32 {
        // SAFETY: a number that is there.
        unsafe { (&raw const (*self.file.get()).flags).read_volatile() }
    }
}
/// None: null, or another library's.
///
/// # Safety
/// Null or a stream, ours or not, that stays open meanwhile.
unsafe fn ours<'a>(stream: *const Stream) -> Option<&'a Stream> {
    // SAFETY: the caller's promise; another library's is as long as ours up to there.
    let magic = !stream.is_null() && unsafe { (*stream).magic.load(Relaxed) } == MAGIC;
    // SAFETY: it is ours.
    magic.then(|| unsafe { &*stream })
}
/// The same, and what the UCRT does when there is none.
///
/// # Safety
/// See `ours`.
unsafe fn valid<'a>(stream: *const Stream, name: &CStr) -> Option<&'a Stream> {
    // SAFETY: the caller's promise.
    let stream = unsafe { ours(stream) };
    if stream.is_none() {
        refuse(INVAL, name, c"not a stream of this runtime");
    }
    stream
}
/// The open ones, by address; for `fflush` of all.
static OPEN: Mutex<Vec<usize>> = Mutex::new(Vec::new());
fn open() -> std::sync::MutexGuard<'static, Vec<usize>> {
    OPEN.lock().unwrap_or_else(PoisonError::into_inner)
}
static STANDARD: LazyLock<[Stream; 3]> = LazyLock::new(|| {
    let mut streams = [READ, WRITE, WRITE | NO_BUFFER].map(|flags| Stream::new(0, &host::OS, flags, TEXT | DEVICE, true));
    for (i, stream) in streams.iter_mut().enumerate() {
        (stream.file.get_mut().file, stream.state.get_mut().descriptor) = (i as i32, i as isize);
    }
    streams
});
/// Standard error has no buffer from its start; its place is only known here.
fn standard(i: usize) -> Option<&'static Stream> {
    let stream = STANDARD.get(i)?;
    // SAFETY: it is never closed, and nobody here holds it.
    let held = unsafe { stream.hold() };
    if held.f.flags & NO_BUFFER != 0 && held.f.base.is_null() {
        held.f.base = stream.small.get().cast();
        (held.f.next, held.f.size) = (held.f.base, 2);
    }
    drop(held);
    Some(stream)
}

impl Held<'_> {
    fn has(&self, flags: i32) -> bool {
        self.f.flags & flags != 0
    }
    fn fail(&mut self) -> i32 {
        self.f.flags |= FAILED;
        EOF
    }
    fn os_seek(&self, offset: i64, from: i32) -> i64 {
        // SAFETY: its descriptor.
        unsafe { (self.state.os.seek)(self.state.descriptor, offset, from) }
    }

    /* ---- the descriptor, with its text mode */
    fn seek_low(&mut self, offset: i64, from: i32) -> bool {
        if self.os_seek(offset, from) < 0 {
            host_failed();
            return false;
        }
        self.state.mode &= !ENDED;
        true
    }
    /// CR LF becomes LF, and Ctrl+Z is the end. How many characters there are; -1: it failed.
    ///
    /// # Safety
    /// That many places.
    unsafe fn read_low(&mut self, to: *mut u8, count: u32) -> i32 {
        if count == 0 || self.state.mode & ENDED != 0 {
            return 0;
        }
        // SAFETY: the caller's promise.
        let got = unsafe { (self.state.os.read)(self.state.descriptor, to.cast(), count as usize) };
        if got < 0 {
            host_failed();
            return -1;
        }
        if got == 0 || self.state.mode & TEXT == 0 {
            return got as i32;
        }
        // SAFETY: that many were read there.
        let text = unsafe { std::slice::from_raw_parts_mut(to, got as usize) };
        self.state.mode &= !LINE_FEED_FIRST;
        if text[0] == b'\n' {
            self.state.mode |= LINE_FEED_FIRST;
        }
        let (mut from, mut to) = (0, 0);
        while from < text.len() {
            let c = text[from];
            from += 1;
            let mut kept = Some(c);
            if c == 0x1a {
                if self.state.mode & DEVICE == 0 {
                    self.state.mode |= ENDED;
                    break;
                }
                from = text.len(); /* a device goes on, but not in this read */
            } else if c == b'\r' {
                if let Some(next) = text.get(from) {
                    if *next == b'\n' {
                        from += 1;
                        kept = Some(b'\n');
                    }
                } else {
                    kept = self.after_return(to == 0);
                }
            }
            if let Some(c) = kept {
                text[to] = c;
                to += 1;
            }
        }
        to as i32
    }
    /// A CR was the last of a read: what is there instead depends on what comes next, which stays to be read. A LF that has
    /// the read for itself is taken now.
    fn after_return(&mut self, alone: bool) -> Option<u8> {
        let mut next = 0u8;
        // SAFETY: one place.
        if unsafe { (self.state.os.read)(self.state.descriptor, (&raw mut next).cast(), 1) } <= 0 {
            return Some(b'\r');
        }
        if next == b'\n' && alone {
            return Some(b'\n');
        }
        self.os_seek(-1, CURRENT);
        (next != b'\n').then_some(b'\r')
    }
    /// LF becomes CR LF. How many of the caller's characters were written; -1: it failed.
    ///
    /// # Safety
    /// That many are there.
    unsafe fn write_low(&mut self, from: *const u8, count: u32) -> i32 {
        if self.state.mode & APPEND != 0 && self.os_seek(0, END) < 0 {
            host_failed();
            return -1;
        }
        // SAFETY: the caller's promise.
        let given = unsafe { std::slice::from_raw_parts(from, count as usize) };
        let text = self.state.mode & TEXT != 0;
        let mut longer = Vec::new();
        if text {
            longer.reserve(given.len() + given.len() / 8);
            for c in given {
                if *c == b'\n' {
                    longer.push(b'\r');
                }
                longer.push(*c);
            }
        }
        let all = if text { &longer } else { given };
        // SAFETY: what is there.
        let written = unsafe { (self.state.os.write)(self.state.descriptor, all.as_ptr().cast(), all.len()) };
        if written < 0 {
            host_failed();
            return -1;
        }
        if !text || written as usize == all.len() {
            return if text { count as i32 } else { written as i32 };
        }
        let mut room = written;
        let fits = |c: &&u8| {
            room -= if **c == b'\n' { 2 } else { 1 };
            room >= 0
        };
        given.iter().take_while(fits).count() as i32
    }

    /* ---- the buffer */
    fn no_buffer(&mut self) {
        self.f.flags |= NO_BUFFER;
        (self.f.base, self.f.size) = (self.stream.small.get().cast(), 2);
        self.empty();
    }
    fn empty(&mut self) {
        (self.f.next, self.f.count) = (self.f.base, 0);
    }
    fn new_buffer(&mut self, size: usize) -> bool {
        let mut buffer = Vec::new();
        if buffer.try_reserve_exact(size).is_err() {
            return false;
        }
        buffer.resize(size, 0);
        self.f.base = buffer.as_mut_ptr();
        self.f.size = size as i32;
        self.state.buffer = buffer;
        self.empty();
        true
    }
    fn first_buffer(&mut self) {
        if self.new_buffer(BUFFER as usize) {
            self.f.flags |= OUR_BUFFER;
        } else {
            self.no_buffer();
        }
    }
    fn filled(&self) -> usize {
        self.f.next as usize - self.f.base as usize
    }
    /// The next character, after a new read.
    fn refill(&mut self) -> i32 {
        if self.has(WRITE) {
            return self.fail();
        }
        self.f.flags |= READ;
        if !self.has(BIG | NO_BUFFER) {
            self.first_buffer();
        }
        self.f.next = self.f.base;
        // SAFETY: its buffer.
        self.f.count = unsafe { self.read_low(self.f.base, self.f.size as u32) };
        if self.f.count <= 0 {
            self.f.flags |= if self.f.count == 0 { AT_END } else { FAILED };
            self.f.count = 0;
            return EOF;
        }
        if !self.has(WRITE | UPDATE) && self.state.mode & (TEXT | ENDED) == TEXT | ENDED {
            self.f.flags |= CTRL_Z;
        }
        if self.f.size == SMALL_BUFFER && self.has(OUR_BUFFER) && !self.has(SETVBUF) {
            self.f.size = BUFFER;
        }
        self.get()
    }
    /// The game may have moved the buffer's place itself, and its count can be below 0.
    fn get(&mut self) -> i32 {
        self.f.count = self.f.count.wrapping_sub(1);
        if self.f.count < 0 {
            return self.refill();
        }
        // SAFETY: there is one left.
        unsafe {
            let c = *self.f.next;
            self.f.next = self.f.next.add(1);
            c.into()
        }
    }
    fn put(&mut self, c: u8) -> i32 {
        self.f.count = self.f.count.wrapping_sub(1);
        if self.f.count < 0 {
            return self.write_out(c);
        }
        // SAFETY: there is room.
        unsafe {
            *self.f.next = c;
            self.f.next = self.f.next.add(1);
        }
        c.into()
    }
    fn flush(&mut self) -> i32 {
        if self.f.flags & (READ | WRITE) != WRITE || !self.has(BIG) {
            return 0;
        }
        let waiting = self.filled() as i32;
        self.empty();
        if waiting <= 0 {
            return 0;
        }
        // SAFETY: that many are in the buffer.
        if unsafe { self.write_low(self.f.base, waiting as u32) } != waiting {
            return self.fail();
        }
        if self.has(UPDATE) {
            self.f.flags &= !WRITE;
        }
        0
    }
    fn at_end(&self) -> bool {
        if self.has(AT_END) {
            return true;
        }
        if self.has(BIG) && self.f.next == self.f.base {
            return false;
        }
        let now = self.os_seek(0, CURRENT);
        if now < 0 {
            return false;
        }
        let end = self.os_seek(0, END);
        self.os_seek(now, SET);
        end == now
    }
    /// The buffer goes out, and this character is the first of the next.
    fn write_out(&mut self, c: u8) -> i32 {
        if !self.has(WRITE | UPDATE) {
            set_errno(BADF);
            return self.fail();
        }
        if self.has(READ) {
            let end = self.at_end();
            self.f.count = 0;
            if !end {
                return self.fail();
            }
            self.f.next = self.f.base;
            self.f.flags &= !READ;
        }
        self.f.flags = (self.f.flags | WRITE) & !AT_END;
        self.f.count = 0;
        if !self.has(BIG | NO_BUFFER) && !self.stream.standard {
            self.first_buffer();
        }
        // SAFETY: its buffer, which has two places at least; or one character.
        let good = unsafe {
            if self.has(BIG) {
                let waiting = self.filled() as i32;
                (self.f.next, self.f.count) = (self.f.base.add(1), self.f.size - 1);
                let mut written = 0;
                if waiting > 0 {
                    written = self.write_low(self.f.base, waiting as u32);
                } else if self.state.mode & APPEND != 0 && !self.seek_low(0, END) {
                    return self.fail();
                }
                *self.f.base = c;
                written == waiting
            } else {
                self.write_low(&c, 1) == 1
            }
        };
        if good { c.into() } else { self.fail() }
    }

    /* ---- where it is */
    fn tell(&mut self) -> i64 {
        self.f.count = self.f.count.max(0);
        let low = self.os_seek(0, CURRENT);
        if low < 0 {
            host_failed();
            return -1;
        }
        let left = i64::from(self.f.count);
        if !self.has(BIG) {
            return low - left;
        }
        let filled = self.filled();
        /* a line's end counts twice in the file */
        // SAFETY: that many are in the buffer.
        let lines = |n: usize| unsafe { std::slice::from_raw_parts(self.f.base, n) }.iter().filter(|c| **c == b'\n').count() as i64;
        let mut offset = filled as i64;
        if self.has(READ | WRITE) {
            if self.state.mode & TEXT != 0 {
                offset += lines(filled);
            }
        } else if !self.has(UPDATE) {
            set_errno(INVAL);
            return -1;
        }
        if low == 0 {
            return offset;
        }
        if !self.has(READ) {
            return low + offset;
        }
        if left == 0 {
            return low;
        }
        let mut read = left + filled as i64;
        if self.state.mode & TEXT != 0 {
            if self.os_seek(0, END) == low {
                read += lines(read as usize) + i64::from(self.has(CTRL_Z));
            } else {
                if self.os_seek(low, SET) == -1 {
                    host_failed();
                    return -1;
                }
                let small = read <= SMALL_BUFFER.into() && self.has(OUR_BUFFER) && !self.has(SETVBUF);
                read = if small { SMALL_BUFFER } else { self.f.size }.into();
                read += i64::from(self.state.mode & LINE_FEED_FIRST != 0);
            }
        }
        low - read + offset
    }
    fn seek(&mut self, mut offset: i64, mut from: i32) -> i32 {
        self.f.flags &= !AT_END;
        /* only read, as it is in the file: the place may be in the buffer */
        if from != END && self.has(BIG | NO_BUFFER) && !self.has(WRITE | UPDATE) && self.f.count > 0 && self.state.mode & TEXT == 0 {
            let left = i64::from(self.f.count);
            let low = if from == SET { self.os_seek(0, CURRENT) } else { left };
            let by = offset.wrapping_sub(low - left);
            if low >= 0 && (-(self.filled() as i64)..=left).contains(&by) {
                // SAFETY: within the buffer.
                self.f.next = unsafe { self.f.next.offset(by as isize) };
                self.f.count -= by as i32;
                return 0;
            }
        }
        if from == CURRENT {
            offset = offset.wrapping_add(self.tell());
            from = SET;
        }
        self.flush();
        self.empty();
        if self.has(UPDATE) {
            self.f.flags &= !(WRITE | READ);
        } else if self.has(READ) && self.has(OUR_BUFFER) && !self.has(SETVBUF) {
            self.f.size = SMALL_BUFFER;
        }
        if self.seek_low(offset, from) { 0 } else { EOF }
    }
    fn rewind(&mut self) {
        self.flush();
        self.empty();
        self.f.flags &= !(FAILED | AT_END);
        self.state.mode &= !ENDED;
        if self.has(UPDATE) {
            self.f.flags &= !(READ | WRITE);
        }
        if !self.seek_low(0, SET) {
            self.fail();
        }
    }

    /* ---- many at once */
    fn buffer_size(&self) -> usize {
        if self.has(BIG | NO_BUFFER) { self.f.size as usize } else { BUFFER as usize }
    }
    /// How many bytes were read.
    ///
    /// # Safety
    /// `room` places, or as many as `total`.
    unsafe fn read(&mut self, mut to: *mut u8, mut room: usize, total: usize) -> usize {
        let small = |done: usize| {
            refuse(RANGE, c"fread_s", c"buffer too small");
            done
        };
        let (mut left, mut size) = (total, self.buffer_size());
        while left > 0 {
            let done = total - left;
            let n;
            // SAFETY: the caller's promise, and what is in the buffer.
            unsafe {
                if self.has(BIG | NO_BUFFER) && self.f.count != 0 {
                    let Ok(count) = usize::try_from(self.f.count) else {
                        self.fail();
                        return done;
                    };
                    n = count.min(left);
                    if n > room {
                        return small(done);
                    }
                    ptr::copy_nonoverlapping(self.f.next, to, n);
                    self.f.next = self.f.next.add(n);
                    self.f.count -= n as i32;
                } else if left >= size {
                    /* right to its place */
                    let most = left.min(i32::MAX as usize);
                    let asked = if size > 0 { most - most % size } else { most };
                    if asked > room {
                        return small(done);
                    }
                    self.empty();
                    let got = self.read_low(to, asked as u32);
                    if got <= 0 {
                        self.f.flags |= if got == 0 { AT_END } else { FAILED };
                        return done;
                    }
                    n = got as usize;
                } else {
                    let c = self.refill();
                    if c == EOF {
                        return done;
                    }
                    if room == 0 {
                        return small(done);
                    }
                    *to = c as u8;
                    size = self.f.size as usize;
                    n = 1;
                }
                to = to.add(n);
            }
            left -= n;
            room -= n;
        }
        total
    }
    /// How many bytes were written.
    ///
    /// # Safety
    /// That many are there.
    unsafe fn write(&mut self, mut from: *const u8, total: usize) -> usize {
        let (mut left, mut size) = (total, self.buffer_size());
        while left > 0 {
            let done = total - left;
            let n;
            // SAFETY: the caller's promise, and the room that is left in the buffer.
            unsafe {
                if self.has(BIG) && self.f.count != 0 {
                    let Ok(count) = usize::try_from(self.f.count) else {
                        self.fail();
                        return done;
                    };
                    if self.has(READ) {
                        return done;
                    }
                    n = count.min(left);
                    ptr::copy_nonoverlapping(from, self.f.next, n);
                    self.f.next = self.f.next.add(n);
                    self.f.count -= n as i32;
                } else if left >= size {
                    if self.has(BIG) && self.flush() != 0 {
                        return done;
                    }
                    let whole = if size > 0 { left - left % size } else { left };
                    let asked = whole.min(i32::MAX as usize - 1);
                    let Ok(written) = usize::try_from(self.write_low(from, asked as u32)) else {
                        self.fail();
                        return done;
                    };
                    if written < asked {
                        self.fail();
                        return done + written;
                    }
                    n = asked;
                } else {
                    if self.write_out(*from) == EOF {
                        return done;
                    }
                    size = self.f.size.max(1) as usize;
                    n = 1;
                }
                from = from.add(n);
            }
            left -= n;
        }
        total
    }
}

/// `fopen`'s mode: the flags, and the descriptor's mode.
fn mode(mode: &[u8]) -> Option<(i32, u32)> {
    let (first, rest) = mode.split_first()?;
    let (mut flags, append) = match first {
        b'r' => (READ, 0),
        b'w' => (WRITE, 0),
        b'a' => (WRITE, APPEND),
        _ => return None,
    };
    let mut text = state::text_by_default();
    for c in rest {
        match c {
            b'+' => flags = UPDATE,
            b't' => text = true,
            b'b' => text = false,
            b'c' => flags |= COMMIT,
            b'n' | b'S' | b'R' | b'T' | b'D' | b'N' | b'x' | b' ' => {}
            b',' => break,
            _ => return None,
        }
    }
    Some((flags | ALLOCATED, append | if text { TEXT } else { 0 }))
}
/// `fflush` of all of them, also the standard ones.
///
/// # Safety
/// Nobody closes one meanwhile.
unsafe fn flush_all() -> i32 {
    let all = open().clone();
    // SAFETY: the caller's promise.
    let all = all.into_iter().map(|s| unsafe { &*(s as *const Stream) }).chain([1, 2].into_iter().filter_map(standard));
    // SAFETY: the caller's promise.
    all.fold(0, |result, stream| if unsafe { stream.hold() }.flush() != 0 { EOF } else { result })
}

/// Functions for C++, and for the table: the same but for the types.
macro_rules! streams {
    ($($(#[$doc:meta])* fn $name:ident($($argument:ident: $kind:ty),*) $(-> $result:ty)? $body:block)*) => {$(
        $(#[$doc])*
        /// # Safety
        /// The arguments are what the C function of that name asks for; the stream is null, or is not closed meanwhile.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name($($argument: $kind),*) $(-> $result)? {
            // SAFETY: the caller's promise.
            unsafe { $body }
        }
    )*};
}
/// The stream with its lock taken; or it is not one, and the call gives this.
macro_rules! held {
    ($stream:expr, $name:literal, $otherwise:expr) => {
        match valid($stream, $name) {
            Some(stream) => stream.hold(),
            None => return $otherwise,
        }
    };
    ($stream:expr, $name:literal) => {
        match valid($stream, $name) {
            Some(stream) => stream.hold(),
            None => return,
        }
    };
}
pub(in crate::guest) mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_stream_host() -> *const Os {
        &host::OS
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_stream_standard(i: u32) -> *const Stream {
        standard(i as usize).map_or(ptr::null(), |s| s)
    }
    streams! {
        /// The stream has the descriptor from now on. `os` is there for good. Null: the mode does not exist.
        fn fgo_guest_stream_open(descriptor: isize, how: *const c_char, os: *const Os) -> *const Stream {
            let Some((flags, mode)) = (!how.is_null()).then(|| CStr::from_ptr(how).to_bytes()).and_then(mode) else {
                return ptr::null();
            };
            let stream = Box::into_raw(Box::new(Stream::new(descriptor, &*os, flags, mode, false)));
            open().push(stream as usize);
            stream
        }
        fn fgo_guest_stream_is(stream: *const Stream) -> bool { ours(stream).is_some() }
        fn fgo_guest_stream_close(stream: *const Stream) -> i32 {
            let mut held = held!(stream, c"fclose", EOF);
            let mut result = held.flush();
            held.f.flags &= !(OUR_BUFFER | SETVBUF);
            held.f.base = null_mut();
            held.empty();
            held.state.buffer = Vec::new();
            if held.stream.standard {
                return result;
            }
            if (held.state.os.close)(held.state.descriptor) != 0 {
                host_failed();
                result = EOF;
            }
            drop(held);
            open().retain(|s| *s != stream as usize);
            (*stream).magic.store(0, Relaxed);
            drop(Box::from_raw(stream.cast_mut()));
            result
        }
        /// Null: all of them.
        fn fgo_guest_stream_flush(stream: *const Stream) -> i32 {
            if stream.is_null() { flush_all() } else { held!(stream, c"fflush", EOF).flush() }
        }
        fn fgo_guest_stream_read(to: *mut u8, room: usize, size: usize, count: usize, stream: *const Stream) -> usize {
            if size == 0 || count == 0 {
                return 0;
            }
            let Some(stream) = valid(stream, c"fread_s") else { return 0 };
            let Some(total) = size.checked_mul(count).filter(|_| !to.is_null()) else {
                refuse(INVAL, c"fread_s", c"invalid buffer");
                return 0;
            };
            stream.hold().read(to, room, total) / size
        }
        fn fgo_guest_stream_write(from: *const u8, size: usize, count: usize, stream: *const Stream) -> usize {
            if size == 0 || count == 0 {
                return 0;
            }
            held!(stream, c"fwrite", 0).write(from, size.wrapping_mul(count)) / size
        }
        fn fgo_guest_stream_getc(stream: *const Stream) -> i32 { held!(stream, c"fgetc", EOF).get() }
        fn fgo_guest_stream_putc(c: i32, stream: *const Stream) -> i32 { held!(stream, c"fputc", EOF).put(c as u8) }
        fn fgo_guest_stream_ungetc(c: i32, stream: *const Stream) -> i32 {
            let mut held = held!(stream, c"ungetc", EOF);
            let written = held.has(UPDATE) && held.has(WRITE);
            if c == EOF || !held.has(READ) && !written {
                return EOF;
            }
            if held.f.base.is_null() {
                held.first_buffer();
            }
            if held.f.next == held.f.base {
                if held.f.count != 0 {
                    return EOF;
                }
                held.f.next = held.f.next.add(1);
            }
            held.f.next = held.f.next.sub(1);
            *held.f.next = c as u8;
            held.f.count += 1;
            held.f.flags = held.f.flags & !AT_END | READ;
            c & 0xff
        }
        fn fgo_guest_stream_gets(to: *mut u8, count: i32, stream: *const Stream) -> *mut u8 {
            if to.is_null() || count <= 0 {
                refuse(INVAL, c"fgets", c"invalid buffer");
                return null_mut();
            }
            let mut held = held!(stream, c"fgets", null_mut());
            let mut n = 0;
            while n < count as usize - 1 {
                let c = held.get();
                if c == EOF {
                    if n == 0 {
                        return null_mut();
                    }
                    break;
                }
                *to.add(n) = c as u8;
                n += 1;
                if c == b'\n'.into() {
                    break;
                }
            }
            *to.add(n) = 0;
            to
        }
        fn fgo_guest_stream_puts(text: *const u8, stream: *const Stream) -> i32 {
            if text.is_null() {
                refuse(INVAL, c"fputs", c"null string");
                return EOF;
            }
            let n = whole(text).len();
            if fgo_guest_stream_write(text, 1, n, stream) == n { 0 } else { EOF }
        }
        fn fgo_guest_stream_seek(stream: *const Stream, offset: i64, from: i32) -> i32 {
            let Some(stream) = valid(stream, c"fseek") else { return EOF };
            if !matches!(from, SET | CURRENT | END) {
                refuse(INVAL, c"fseek", c"invalid origin");
                return EOF;
            }
            stream.hold().seek(offset, from)
        }
        fn fgo_guest_stream_tell(stream: *const Stream) -> i64 { held!(stream, c"ftell", -1).tell() }
        fn fgo_guest_stream_rewind(stream: *const Stream) { held!(stream, c"rewind").rewind() }
        fn fgo_guest_stream_eof(stream: *const Stream) -> i32 { valid(stream, c"feof").map_or(0, |s| s.flags() & AT_END) }
        fn fgo_guest_stream_error(stream: *const Stream) -> i32 { valid(stream, c"ferror").map_or(0, |s| s.flags() & FAILED) }
        fn fgo_guest_stream_clear(stream: *const Stream) {
            let held = held!(stream, c"clearerr");
            held.f.flags &= !(FAILED | AT_END);
            held.state.mode &= !ENDED;
        }
        fn fgo_guest_stream_get_place(stream: *const Stream, place: *mut i64) -> i32 {
            if place.is_null() {
                refuse(INVAL, c"fgetpos", c"null position");
                return EOF;
            }
            *place = fgo_guest_stream_tell(stream);
            if *place == -1 { EOF } else { 0 }
        }
        fn fgo_guest_stream_set_place(stream: *const Stream, place: *const i64) -> i32 {
            if place.is_null() {
                refuse(INVAL, c"fsetpos", c"null position");
                return EOF;
            }
            fgo_guest_stream_seek(stream, *place, SET)
        }
        fn fgo_guest_stream_setvbuf(stream: *const Stream, buffer: *mut u8, mode: i32, size: usize) -> i32 {
            const NONE: i32 = 0x4;
            let Some(stream) = valid(stream, c"setvbuf") else { return EOF };
            if !matches!(mode, NONE | 0 | 0x40) {
                refuse(INVAL, c"setvbuf", c"invalid mode");
                return EOF;
            }
            if mode != NONE && !(2..=i32::MAX as usize).contains(&size) {
                refuse(INVAL, c"setvbuf", c"invalid size");
                return EOF;
            }
            let mut held = stream.hold();
            held.flush();
            held.state.buffer = Vec::new();
            held.f.flags &= !(BIG | NO_BUFFER | SETVBUF | OF_STANDARD | CTRL_Z);
            held.f.base = null_mut();
            held.empty();
            let size = size & !1;
            if mode == NONE {
                held.no_buffer();
            } else if !buffer.is_null() {
                (held.f.base, held.f.size) = (buffer, size as i32);
                held.empty();
                held.f.flags |= USER_BUFFER | SETVBUF;
            } else if held.new_buffer(size) {
                held.f.flags |= OUR_BUFFER | SETVBUF;
            } else {
                return EOF;
            }
            0
        }
        fn fgo_guest_stream_lock(stream: *const Stream) {
            if let Some(stream) = ours(stream) {
                stream.lock.lock();
            }
        }
        fn fgo_guest_stream_unlock(stream: *const Stream) {
            if let Some(stream) = ours(stream) {
                stream.lock.unlock();
            }
        }
        /// Where the stream keeps them.
        fn fgo_guest_stream_buffer(stream: *const Stream, base: *mut *mut *mut u8, next: *mut *mut *mut u8, count: *mut *mut i32) {
            let Some(stream) = ours(stream) else {
                refuse(INVAL, c"_get_stream_buffer_pointers", c"not a stream");
                return;
            };
            let file = stream.file.get();
            if !base.is_null() {
                *base = &raw mut (*file).base;
            }
            if !next.is_null() {
                *next = &raw mut (*file).next;
            }
            if !count.is_null() {
                *count = &raw mut (*file).count;
            }
        }
        fn fgo_guest_stream_printf(options: u64, stream: *const Stream, text: *const u8, arguments: u64) -> i32 {
            let Some(stream) = valid(stream, c"vfprintf") else { return EOF };
            if text.is_null() {
                refuse(INVAL, c"vfprintf", c"null format");
                return EOF;
            }
            let mut held = stream.hold();
            let (good, written) = format::format(options, text, arguments, c"printf", &mut |bytes| _ = held.write(bytes.as_ptr(), bytes.len()));
            if !good || held.has(FAILED) {
                return EOF;
            }
            if stream.standard && held.state.descriptor == 2 {
                held.flush();
            }
            i32::try_from(written).unwrap_or(EOF)
        }
    }
}
pub(super) use calls::*;
mod calls {
    use super::{ffi::*, *};
    calls! {
        fflush(s) { int(fgo_guest_stream_flush(s as _)) }
        feof(s) { int(fgo_guest_stream_eof(s as _)) }
        ferror(s) { int(fgo_guest_stream_error(s as _)) }
        clearerr(s) { fgo_guest_stream_clear(s as _); 0 }
        fgetc(s) { int(fgo_guest_stream_getc(s as _)) }
        fputc(c, s) { int(fgo_guest_stream_putc(c as i32, s as _)) }
        ungetc(c, s) { int(fgo_guest_stream_ungetc(c as i32, s as _)) }
        fgets(to, count, s) { fgo_guest_stream_gets(to as _, count as i32, s as _) as u64 }
        fputs(text, s) { int(fgo_guest_stream_puts(text as _, s as _)) }
        ftell(s) { int(i32::try_from(fgo_guest_stream_tell(s as _)).unwrap_or(-1)) }
        rewind(s) { fgo_guest_stream_rewind(s as _); 0 }
        fgetpos(s, place) { int(fgo_guest_stream_get_place(s as _, place as _)) }
        fsetpos(s, place) { int(fgo_guest_stream_set_place(s as _, place as _)) }
        setvbuf(s, buffer, mode, size) { int(fgo_guest_stream_setvbuf(s as _, buffer as _, mode as i32, size as usize)) }
        lock_file(s) { fgo_guest_stream_lock(s as _); 0 }
        unlock_file(s) { fgo_guest_stream_unlock(s as _); 0 }
        buffer_pointers(s, base, next, count) { fgo_guest_stream_buffer(s as _, base as _, next as _, count as _); 0 }
        fread_s(to, room, size, count, s) { fgo_guest_stream_read(to as _, room as usize, size as usize, count as usize, s as _) as u64 }
        iob(i) { fgo_guest_stream_standard(i as u32) as u64 }
        vfprintf(options, s, text, _locale, arguments) { int(fgo_guest_stream_printf(options, s as _, text as _, arguments)) }
    }
}
