//! Memory, small sums, and what the runtime keeps: the locale, the modes, the processor's rules for numbers.
use super::*;
use error::INVAL;
use std::sync::atomic::{AtomicI32, Ordering::Relaxed};

mod host {
    use std::ffi::c_void;
    unsafe extern "C" {
        pub fn calloc(count: usize, size: usize) -> *mut c_void;
        pub fn realloc(memory: *mut c_void, size: usize) -> *mut c_void;
        pub fn free(memory: *mut c_void);
    }
    #[cfg(windows)]
    unsafe extern "C" {
        #[link_name = "_aligned_malloc"]
        pub fn aligned_malloc(size: usize, alignment: usize) -> *mut c_void;
        #[link_name = "_aligned_free"]
        pub fn aligned_free(memory: *mut c_void);
    }
    #[cfg(windows)]
    #[link(name = "kernel32")]
    unsafe extern "system" {
        pub safe fn GetProcessHeap() -> *mut c_void;
    }
    #[cfg(not(windows))]
    pub use free as aligned_free;
    #[cfg(not(windows))]
    pub unsafe fn aligned_malloc(size: usize, alignment: usize) -> *mut c_void {
        unsafe extern "C" {
            fn posix_memalign(memory: *mut *mut c_void, alignment: usize, size: usize) -> i32;
        }
        let mut memory = std::ptr::null_mut();
        // SAFETY: a place for the pointer; the caller asks for a power of 2.
        if unsafe { posix_memalign(&mut memory, alignment, size.max(1)) } != 0 {
            super::set_errno(super::error::NOMEM);
            return std::ptr::null_mut();
        }
        memory
    }
}
thread_local! {
    static RANDOM: Cell<u32> = const { Cell::new(1) };
    static THREAD_LOCALE: Cell<i32> = const { Cell::new(2) };
    static MESSAGE: Cell<[u8; 128]> = const { Cell::new([0; 128]) };
}
const TEXT: i32 = 0x4000;
const BINARY: i32 = 0x8000;
static FILE_MODE: AtomicI32 = AtomicI32::new(TEXT);
static COMMIT_MODE: AtomicI32 = AtomicI32::new(0);
static NEW_MODE: AtomicI32 = AtomicI32::new(0);
/// Whether a file is opened as text when nothing is said.
pub fn text_by_default() -> bool {
    FILE_MODE.load(Relaxed) != BINARY
}

calls! {
    abs(v) { int((v as i32).wrapping_abs()) }
    llabs(v) { (v as i64).wrapping_abs() as u64 }
    /// a * b / c, a half goes away from 0; -1 when there is no answer.
    mul_div(a, b, c) {
        let (n, d) = (i64::from(a as i32) * i64::from(b as i32), i64::from(c as i32));
        if d == 0 {
            return int(-1);
        }
        let half_up = i64::from(2 * (n % d).abs() >= d.abs());
        int(i32::try_from(n / d + if (n < 0) == (d < 0) { half_up } else { -half_up }).unwrap_or(-1))
    }
    byteswap_uint64(v) { v.swap_bytes() }
    byteswap_ulong(v) { (v as u32).swap_bytes().into() }
    byteswap_ushort(v) { (v as u16).swap_bytes().into() }
    srand(seed) {
        RANDOM.set(seed as u32);
        0
    }
    rand() {
        let next = RANDOM.get().wrapping_mul(214_013).wrapping_add(2_531_011);
        RANDOM.set(next);
        (next >> 16 & 0x7fff).into()
    }

    calloc(count, size) { host::calloc(count as usize, size as usize) as u64 }
    realloc(memory, size) { host::realloc(memory as *mut c_void, size as usize) as u64 }
    local_free(memory) {
        host::free(memory as *mut c_void);
        0
    }
    aligned_malloc(size, alignment) {
        if !alignment.is_power_of_two() {
            refuse(INVAL, c"_aligned_malloc", c"alignment is not a power of 2");
            return 0;
        }
        host::aligned_malloc(size as usize, alignment.max(8) as usize) as u64
    }
    aligned_free(memory) {
        host::aligned_free(memory as *mut c_void);
        0
    }
    set_new_mode(mode) { int(NEW_MODE.swap(mode as i32, Relaxed)) }
    /// What the game gives to the kernel's functions for memory: Windows' own; elsewhere a number that ours know.
    get_heap_handle() {
        #[cfg(windows)]
        return host::GetProcessHeap() as u64;
        #[cfg(not(windows))]
        0x7E5B_0000_0000
    }

    errno() { ERRNO.with(Cell::as_ptr) as u64 }
    configthreadlocale(wanted) {
        let old = THREAD_LOCALE.get();
        match wanted as i32 {
            v @ 1..=2 => THREAD_LOCALE.set(v),
            0 | -1 => {}
            _ => {
                refuse(INVAL, c"_configthreadlocale", c"invalid argument");
                return int(-1);
            }
        }
        int(old)
    }
    set_fmode(mode) {
        if !matches!(mode as i32, TEXT | BINARY) {
            return int(refuse(INVAL, c"_set_fmode", c"invalid mode"));
        }
        FILE_MODE.store(mode as i32, Relaxed);
        0
    }
    p_commode() { COMMIT_MODE.as_ptr() as u64 }
    /// There is only "C" here; of any other one it says that it is not there.
    setlocale(category, name) {
        if !(0..=5).contains(&(category as i32)) {
            refuse(INVAL, c"setlocale", c"invalid category");
            return 0;
        }
        if name == 0 || CStr::from_ptr(name as *const c_char) == c"C" { c"C".as_ptr() as u64 } else { 0 }
    }
    localeconv() { LOCALE.0.get() as u64 }
    /// In a place of this thread, until the next one.
    strerror(error) {
        MESSAGE.with(|place| {
            put(place.as_ptr().cast(), 128, message(error as i32));
            place.as_ptr() as u64
        })
    }
    strerror_s(to, size, error) {
        if to == 0 || size == 0 {
            return int(refuse(INVAL, c"strerror_s", c"null or empty buffer"));
        }
        put(to as *mut u8, size as usize, message(error as i32));
        0
    }
    controlfp_s(current, value, mask) {
        let mask = mask as u32;
        let wrong = mask & !(MASKS | ROUNDING | DENORMALS | PRECISION | INFINITY) != 0;
        let (register, used) = (mxcsr(), mask & (MASKS | ROUNDING | DENORMALS)); /* the two others mean nothing on x64 */
        if !wrong && used != 0 {
            set_mxcsr(to_mxcsr(control(register) & !used | value as u32 & used, register));
        }
        if current != 0 {
            *(current as *mut u32) = control(mxcsr());
        }
        if wrong { int(refuse(INVAL, c"_controlfp_s", c"invalid mask")) } else { 0 }
    }
}
/// As much of the text as there is place for, and a 0.
///
/// # Safety
/// `size` places, at least one.
unsafe fn put(to: *mut u8, size: usize, text: &str) {
    let n = text.len().min(size - 1);
    // SAFETY: the caller's promise.
    unsafe {
        to.copy_from_nonoverlapping(text.as_ptr(), n);
        *to.add(n) = 0;
    }
}

/// Microsoft's `struct lconv`.
#[repr(C)]
struct Conventions {
    /// The sign before a number's fraction, then nine texts for thousands and money.
    texts: [*const c_char; 10],
    /// How money is written: not said.
    numbers: [i8; 8],
    wide: [*const u16; 8],
}
const _: () = assert!(size_of::<Conventions>() == 152);
struct Kept(std::cell::UnsafeCell<Conventions>);
// SAFETY: only the game reads it, or writes it as it could write the original's.
unsafe impl Sync for Kept {}
static LOCALE: Kept = {
    static POINT: [u16; 2] = [b'.' as u16, 0];
    let (mut texts, mut wide) = ([c"".as_ptr(); 10], [&raw const POINT[1]; 8]);
    (texts[0], wide[0]) = (c".".as_ptr(), &raw const POINT[0]);
    Kept(std::cell::UnsafeCell::new(Conventions { texts, numbers: [i8::MAX; 8], wide }))
};

#[rustfmt::skip]
const MESSAGES: [&str; 43] = ["No error", "Operation not permitted", "No such file or directory", "No such process",
    "Interrupted function call", "Input/output error", "No such device or address", "Arg list too long", "Exec format error",
    "Bad file descriptor", "No child processes", "Resource temporarily unavailable", "Not enough space", "Permission denied",
    "Bad address", "Unknown error", "Resource device", "File exists", "Improper link", "No such device", "Not a directory",
    "Is a directory", "Invalid argument", "Too many open files in system", "Too many open files", "Inappropriate I/O control operation",
    "Unknown error", "File too large", "No space left on device", "Invalid seek", "Read-only file system", "Too many links",
    "Broken pipe", "Domain error", "Result too large", "Unknown error", "Resource deadlock avoided", "Unknown error",
    "Filename too long", "No locks available", "Function not implemented", "Directory not empty", "Illegal byte sequence"];
fn message(error: i32) -> &'static str {
    usize::try_from(error).ok().and_then(|e| MESSAGES.get(e)).unwrap_or(&"Unknown error")
}

/* the UCRT's word for the processor's rules, and the processor's own register (MXCSR) */
const MASKS: u32 = 0x8001f;
const ROUNDING: u32 = 0x300;
const DENORMALS: u32 = 0x300_0000;
const PRECISION: u32 = 0x3_0000;
const INFINITY: u32 = 0x4_0000;
/// Always there on x64: the exception for denormals cannot be let through.
const DENORMAL_MASK: u32 = 0x8_0000;
/// Exceptions that are held back: in the word, in the register.
const EXCEPTIONS: [(u32, u32); 5] = [(0x10, 0x80), (0x8, 0x200), (0x4, 0x400), (0x2, 0x800), (0x1, 0x1000)];
/// What becomes 0: results (0x8000), arguments (0x40).
const FLUSHED: [u32; 4] = [0, 0x8040, 0x40, 0x8000];
fn control(register: u32) -> u32 {
    let masks: u32 = EXCEPTIONS.iter().filter(|(_, bit)| register & bit != 0).map(|(word, _)| word).sum();
    let flushed = FLUSHED.iter().position(|bits| register & 0x8040 == *bits).unwrap_or(0) as u32;
    DENORMAL_MASK | masks | (register >> 13 & 3) << 8 | flushed << 24
}
fn to_mxcsr(word: u32, register: u32) -> u32 {
    let masks: u32 = EXCEPTIONS.iter().filter(|(bit, _)| word & bit != 0).map(|(_, register)| register).sum();
    register & !0xffc0 | 0x100 | masks | (word >> 8 & 3) << 13 | FLUSHED[(word >> 24 & 3) as usize]
}
#[cfg(target_arch = "x86_64")]
fn mxcsr() -> u32 {
    let mut value = 0u32;
    // SAFETY: it only writes the register to the place.
    unsafe { std::arch::asm!("stmxcsr [{}]", in(reg) &mut value, options(nostack, preserves_flags)) }
    value
}
/// The game's code runs with it on this thread; ours does no sums that it could change.
#[cfg(target_arch = "x86_64")]
fn set_mxcsr(value: u32) {
    // SAFETY: a value that `to_mxcsr` made from one of the register's own.
    unsafe { std::arch::asm!("ldmxcsr [{}]", in(reg) &value, options(nostack, preserves_flags, readonly)) }
}
/* another processor: only kept (the C++ version, which Android uses, sets that processor's own) */
#[cfg(not(target_arch = "x86_64"))]
thread_local!(static REGISTER: Cell<u32> = const { Cell::new(0x1f80) });
#[cfg(not(target_arch = "x86_64"))]
fn mxcsr() -> u32 {
    REGISTER.get()
}
#[cfg(not(target_arch = "x86_64"))]
fn set_mxcsr(value: u32) {
    REGISTER.set(value);
}
