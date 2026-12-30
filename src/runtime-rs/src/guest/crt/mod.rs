//! The C runtime functions that the game imports, with the Universal CRT's exact rules, on any system (contracts:
//! `src/guest/boot/executor/guest_crt.h` and `guest_stdio.h`, whose C++ names lead here through `guest_crt_rust.cpp`).
//!
//! The game's memory is ours: a pointer of the game is one here. Its `long` has 32 bits, its `wchar_t` 16, and a list of
//! arguments is a pointer to places of 8 bytes. A function of the table takes and gives registers.
//! Reference for the behaviour: the installed UCRT and vcruntime sources; nothing is copied from them.
use std::{
    cell::Cell,
    ffi::{CStr, c_char, c_void},
    sync::{PoisonError, RwLock},
};

/// Functions of the table. The game calls them as it would call the C function of that name.
macro_rules! calls {
    ($($(#[$doc:meta])* $name:ident($($argument:ident),*) $body:block)*) => {$(
        $(#[$doc])*
        ///
        /// # Safety
        /// The arguments are what the C function of that name asks for.
        #[allow(unused_unsafe)]
        pub(in crate::guest::crt) unsafe extern "C" fn $name($($argument: u64),*) -> u64 {
            // SAFETY: the caller's promise.
            unsafe { $body }
        }
    )*};
}

pub mod format;
mod rtti;
mod scan;
mod state;
pub mod stream;
mod table;
mod text;
mod time;

/// The UCRT's numbers of errors.
pub(super) mod error {
    pub const BADF: i32 = 9;
    pub const NOMEM: i32 = 12;
    pub const INVAL: i32 = 22;
    pub const RANGE: i32 = 34;
    pub const ILSEQ: i32 = 42;
    pub const TRUNCATE: i32 = 80;
}
thread_local!(static ERRNO: Cell<i32> = const { Cell::new(0) });
fn set_errno(error: i32) {
    ERRNO.set(error);
}
/// A host's error in the UCRT's numbers.
pub(in crate::guest) fn ucrt_errno(host: i32) -> i32 {
    if cfg!(windows) {
        return host;
    }
    /* the console has FreeBSD's numbers */
    #[cfg(fgo_ps5)]
    let host = match host {
        11 => 35,
        35 => 11,
        63 => 36,
        77 => 37,
        78 => 38,
        66 => 39,
        86 => 84,
        45 => 95,
        60 => 110,
        36.. => 200,
        same => same,
    };
    match host {
        15 | 26 => error::INVAL,
        0..=34 => host,
        35 => 36,   /* EDEADLK */
        36 => 38,   /* ENAMETOOLONG */
        37 => 39,   /* ENOLCK */
        38 => 40,   /* ENOSYS */
        39 => 41,   /* ENOTEMPTY */
        84 => 42,   /* EILSEQ */
        95 => 129,  /* ENOTSUP */
        110 => 138, /* ETIMEDOUT */
        _ => error::INVAL,
    }
}

/// `gcrt::Hooks`: what the program around us does about a wrong argument, and about a C++ exception of the runtime. The second
/// does not come back; it leaves by a jump, never by a C++ exception, which could not pass through here.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Hooks {
    invalid_parameter: Option<unsafe extern "C" fn(*const c_char, *const c_char)>,
    raise: Option<unsafe extern "C" fn(*const c_char, *const c_char)>,
}
static HOOKS: RwLock<Hooks> = RwLock::new(Hooks { invalid_parameter: None, raise: None });
fn hooks() -> Hooks {
    *HOOKS.read().unwrap_or_else(PoisonError::into_inner)
}
/// The UCRT's path for a wrong argument; the call then gives its error.
fn invalid(function: &CStr, detail: &CStr) {
    if let Some(hook) = hooks().invalid_parameter {
        // SAFETY: both are texts; the hook is the program's.
        unsafe { hook(function.as_ptr(), detail.as_ptr()) }
    }
}
/// The same with its error number, which it gives back.
fn refuse(error: i32, function: &CStr, detail: &CStr) -> i32 {
    set_errno(error);
    invalid(function, detail);
    error
}
fn raise(kind: &CStr, message: &CStr) {
    if let Some(hook) = hooks().raise {
        // SAFETY: see `invalid`.
        unsafe { hook(kind.as_ptr(), message.as_ptr()) }
    }
}

/// An `int` as the game gets it.
fn int(v: i32) -> u64 {
    v as u32 as u64
}
/// A character of the game: 8 bits or 16.
pub trait Char: Copy + Eq + From<u8> + Into<u32> {
    /// The low part of it.
    fn cut(v: u32) -> Self;
}
impl Char for u8 {
    fn cut(v: u32) -> Self {
        v as u8
    }
}
impl Char for u16 {
    fn cut(v: u32) -> Self {
        v as u16
    }
}
/// The characters of a string up to its 0, each read when it is asked for.
///
/// # Safety
/// A string of the game that ends with 0, or of which no more is asked for than there is.
unsafe fn chars<C: Char>(text: *const C) -> impl Iterator<Item = C> {
    // SAFETY: the caller's promise; nothing after the 0 is read.
    (0..).map(move |i| unsafe { text.add(i).read() }).take_while(|c| *c != C::from(0))
}
/// The whole string, without its 0.
///
/// # Safety
/// See `chars`; it stays as it is meanwhile.
unsafe fn whole<'a, C: Char>(text: *const C) -> &'a [C] {
    // SAFETY: the caller's promise.
    unsafe { std::slice::from_raw_parts(text, chars(text).count()) }
}

/// `gcrt::Entry`: a function, and which registers it takes.
#[repr(C)]
pub struct Entry {
    name: *const c_char,
    shape: i32,
    function: *const c_void,
}
// SAFETY: texts and functions, there for good.
unsafe impl Sync for Entry {}

pub(in crate::guest) mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_errno() -> *mut i32 {
        ERRNO.with(Cell::as_ptr)
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_errno_from_host(host: i32) -> i32 {
        ucrt_errno(host)
    }
    /// # Safety
    /// Hooks that can be called with two texts, for good.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_crt_set_hooks(hooks: *const Hooks) {
        // SAFETY: the caller's promise.
        *HOOKS.write().unwrap_or_else(PoisonError::into_inner) = unsafe { *hooks };
    }
    /// # Safety
    /// A string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_crt_lookup(name: *const c_char) -> *const Entry {
        // SAFETY: the caller's promise.
        table::find(&[table::CRT, table::MATH], unsafe { CStr::from_ptr(name) })
    }
    /// # Safety
    /// A string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_stream_lookup(name: *const c_char) -> *const Entry {
        // SAFETY: the caller's promise.
        table::find(&[table::STREAMS], unsafe { CStr::from_ptr(name) })
    }
    /// # Safety
    /// A place for the count.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_crt_entries(count: *mut usize) -> *const Entry {
        // SAFETY: the caller's promise.
        unsafe { *count = table::CRT.len() }
        table::CRT.as_ptr()
    }
    /// # Safety
    /// A string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_wide_length(text: *const u16) -> usize {
        // SAFETY: the caller's promise.
        unsafe { chars(text) }.count()
    }
    /// # Safety
    /// See `scan::scan`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_scan(options: u64, input: *const u8, count: usize, format: *const u8, arguments: u64) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { scan::scan(options, input, count, format, arguments) }
    }
}
