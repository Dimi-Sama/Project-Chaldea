//! The game's file calls (contract: `src/guest/boot/executor/guest_files.h`): from its registers and its memory to
//! `boot_files`, whose C functions they use, or to a stream of `crt` with the owned runtime.
//!
//! The backend is one for all threads, so its lock is held around each use of it. It is never held while the game's memory is
//! read or written: a bad address there leaves this code by a jump.
use super::{
    crt::{
        stream::{Stream, ffi::*},
        ucrt_errno,
    },
    eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX},
};
use crate::boot_files::{Files, OpenFile, bridge::*, ffi::*, host_errno, set_host_errno};
use std::ffi::{CStr, CString, c_char, c_int, c_void};

const EINVAL: i32 = 22;
const EBUSY: i32 = 16;
const ENAMETOOLONG: i32 = if cfg!(windows) { 38 } else if cfg!(fgo_ps5) { 63 } else { 36 };
/* what MoveFileEx is asked, and its error for a bad name */
const REPLACE_EXISTING: u32 = 1;
const WRITE_THROUGH: u32 = 8;
const INVALID_PARAMETER: u32 = 87;
/// The longest path and the longest mode, with the 0 at the end.
const PATH: usize = 4096;
const MODE: usize = 64;
const PART: usize = 65536;
const END: c_int = 2;
/// What a call gives for a failure, in the low half of the register.
const FAILED: u64 = u32::MAX as u64;
const NO_SEARCH: u64 = u64::MAX;

/// `fgo_guest_files_host`
#[repr(C)]
pub struct Host {
    files: *mut Files,
    searches: *mut Bridge,
    lock: unsafe extern "C" fn(*mut c_void, u32),
    context: *mut c_void,
    log: unsafe extern "C" fn(*mut c_void, *const c_char),
    note: unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char, u32),
    last_error: unsafe extern "C" fn(u32),
    owned_runtime: u32,
    trace: u32,
}
impl Host {
    /// Does it with the backend's lock.
    fn alone<T>(&self, act: impl FnOnce() -> T) -> T {
        // SAFETY: the promise of `fgo_guest_files_call`.
        unsafe { (self.lock)(self.context, 1) };
        let result = act();
        // SAFETY: the same.
        unsafe { (self.lock)(self.context, 0) };
        result
    }
}

struct Call<'a> {
    m: Machine,
    host: &'a Host,
    thread: *mut c_void,
}
/// 0, or the C library's -1.
fn status(result: c_int) -> u64 {
    result as u32 as u64
}
impl Call<'_> {
    fn log(&self, text: std::fmt::Arguments) {
        let text = CString::new(text.to_string()).unwrap_or_default();
        // SAFETY: the promise of `fgo_guest_files_call`.
        unsafe { (self.host.log)(self.thread, text.as_ptr()) }
    }
    fn note(&self, operation: &CStr, path: &CStr, found: bool) {
        // SAFETY: the same.
        unsafe { (self.host.note)(self.thread, operation.as_ptr(), path.as_ptr(), found.into()) }
    }
    fn owned(&self) -> bool {
        self.host.owned_runtime != 0
    }
    fn trace(&self, text: std::fmt::Arguments) {
        if self.host.trace != 0 {
            self.log(format_args!("portable.owned_file {text}"));
        }
    }
    /// The error of the host's C library, for the game's own one.
    fn pass_error(&self) {
        if self.owned() {
            // SAFETY: this thread's own number.
            unsafe { *super::crt::ffi::fgo_guest_errno() = ucrt_errno(host_errno()) }
        }
    }
    /// The fifth argument and the ones after it.
    fn stacked(&self, i: u64) -> u64 {
        self.m.memory.get(self.m.stack() + 0x20 + 8 * i)
    }
    /// A text of the game, copied; its error is in `errno`.
    fn text(&self, register: usize, room: usize) -> Option<CString> {
        let at = self.m.general(register);
        if at == 0 {
            set_host_errno(EINVAL);
            return None;
        }
        let text: Vec<u8> = self.m.memory.text(at).take(room).collect();
        if text.len() == room {
            set_host_errno(ENAMETOOLONG);
            return None;
        }
        CString::new(text).ok()
    }
    fn give(&self, to: u64, bytes: &[u8]) {
        self.m.memory.copy(to, bytes.as_ptr() as u64, bytes.len());
    }
    /// The stream of the owned runtime in this register.
    fn stream(&self, register: usize) -> Option<*const Stream> {
        let stream = self.m.general(register) as *const Stream;
        // SAFETY: the game's streams all come from here, so there is one at the address, or null.
        (self.owned() && unsafe { fgo_guest_stream_is(stream) }).then_some(stream)
    }
    /// The backend's file for the C stream in this register; with the lock.
    fn file(&self, register: usize) -> Option<*mut OpenFile> {
        // SAFETY: the promise of `fgo_guest_files_call`; the address is only compared.
        let file = unsafe { fgo_boot_files_lookup_native_file(self.host.files, self.m.general(register) as *const c_void) };
        (!file.is_null()).then_some(file)
    }

    fn stat(&self) -> u64 {
        let (path, to) = (self.text(RCX, PATH), self.m.general(RDX));
        let (Some(path), true) = (path, to != 0) else {
            if to == 0 {
                set_host_errno(EINVAL);
            }
            return FAILED;
        };
        let mut record = [0; STAT_BYTES];
        let result = self.host.alone(|| {
            // SAFETY: the promise of `fgo_guest_files_call`.
            let result = unsafe { fgo_boot_file_stat64(self.host.files, path.as_ptr(), &mut record, STAT_BYTES as u64) };
            if result != 0 {
                self.pass_error();
            }
            result
        });
        if result == 0 {
            self.give(to, &record);
        }
        self.note(c"stat", &path, result == 0);
        status(result)
    }
    /// `mkdir`, `remove`, `rmdir`
    fn change(&self, act: unsafe extern "C" fn(*mut Files, *const c_char) -> c_int) -> u64 {
        // SAFETY: the promise of `fgo_guest_files_call`.
        let result = self.text(RCX, PATH).map_or(-1, |path| self.host.alone(|| unsafe { act(self.host.files, path.as_ptr()) }));
        if result != 0 {
            self.pass_error();
        }
        status(result)
    }
    fn names(&self) -> Option<(CString, CString)> {
        Some((self.text(RCX, PATH)?, self.text(RDX, PATH)?))
    }
    fn rename(&self) -> u64 {
        let rename = |(from, to): (CString, CString)| {
            // SAFETY: the promise of `fgo_guest_files_call`.
            self.host.alone(|| unsafe { fgo_boot_files_rename(self.host.files, from.as_ptr(), to.as_ptr()) })
        };
        let result = self.names().map_or(-1, rename);
        if result != 0 {
            self.pass_error();
        }
        status(result)
    }
    /// `MoveFileExA`: the game saves its settings beside the old ones, then puts them in their place. A move that is put off, or
    /// that copies, is not provided.
    fn replace(&self) -> Option<u64> {
        let flags = self.m.general(R8) as u32;
        if flags & !(REPLACE_EXISTING | WRITE_THROUGH) != 0 {
            self.log(format_args!("SERVICE MoveFileExA flags {flags:x} are not provided"));
            return None;
        }
        let (mut error, mut moved) = (INVALID_PARAMETER, false);
        if let Some((from, to)) = self.names() {
            // SAFETY: the promise of `fgo_guest_files_call`.
            moved = self.host.alone(|| unsafe { fgo_boot_files_move(self.host.files, from.as_ptr(), to.as_ptr(), flags, &mut error) }) == 0;
            let (from, to, code) = (from.to_string_lossy(), to.to_string_lossy(), if moved { 0 } else { error });
            self.log(format_args!("FILES MoveFileExA \"{from}\" -> \"{to}\" flags={flags:x}: {} (error {code})", if moved { "moved" } else { "failed" }));
        }
        if !moved {
            // SAFETY: the same.
            unsafe { (self.host.last_error)(error) };
        }
        Some(moved.into())
    }

    /// A stream of the owned runtime, over a descriptor of the backend; with the lock. Null: the error is in `errno`.
    fn owned_open(&self, path: &CStr, mode: &CStr) -> u64 {
        let (name, how) = (path.to_string_lossy(), mode.to_string_lossy());
        // SAFETY: the promise of `fgo_guest_files_call`; the descriptor is the stream's, or closed here.
        unsafe {
            let mut descriptor = -1;
            if fgo_boot_files_open_descriptor(self.host.files, path.as_ptr(), mode.as_ptr(), &mut descriptor) != 0 {
                let error = host_errno();
                self.trace(format_args!("fopen {name} mode={how} failed errno={error}"));
                set_host_errno(error);
                return 0;
            }
            let os = fgo_guest_stream_host();
            let stream = fgo_guest_stream_open(descriptor as isize, mode.as_ptr(), os);
            if stream.is_null() {
                ((*os).close)(descriptor as isize);
                set_host_errno(EINVAL);
                return 0;
            }
            self.trace(format_args!("fopen {name} mode={how} fd={descriptor} stream={stream:p}"));
            stream as u64
        }
    }
    /// The stream that the game gets, or 0; with the lock.
    fn open(&self, path: &CStr, mode: &CStr) -> u64 {
        if self.owned() {
            return self.owned_open(path, mode);
        }
        // SAFETY: the promise of `fgo_guest_files_call`.
        unsafe {
            let file = fgo_boot_files_open(self.host.files, path.as_ptr(), mode.as_ptr());
            if file.is_null() { 0 } else { fgo_boot_files_borrow_native_file(file) as u64 }
        }
    }
    fn fopen(&self) -> u64 {
        let named = self.text(RCX, PATH).and_then(|path| Some((path, self.text(RDX, MODE)?)));
        let stream = named.map_or(0, |(path, mode)| self.host.alone(|| self.open(&path, &mode)));
        if stream == 0 {
            self.pass_error();
        }
        stream
    }
    fn fopen_s(&self) -> u64 {
        let to = self.m.general(RCX);
        if to == 0 {
            set_host_errno(EINVAL);
        }
        let named = (to != 0).then(|| self.text(RDX, PATH)).flatten().and_then(|path| Some((path, self.text(R8, MODE)?)));
        let (stream, error) = match named {
            Some((path, mode)) => self.host.alone(|| {
                let stream = self.open(&path, &mode);
                let error = || if self.owned() { ucrt_errno(host_errno()) } else { host_errno() };
                (stream, if stream != 0 { 0 } else { error() })
            }),
            None => (0, host_errno()),
        };
        if error != 0 && self.owned() {
            // SAFETY: this thread's own number.
            unsafe { *super::crt::ffi::fgo_guest_errno() = error }
        }
        if to != 0 {
            self.m.memory.set(to, stream);
        }
        status(error)
    }
    /// `std::_Fiopen`: the file of a C++ stream, which closes it by itself. The mode is made of `std::ios_base::openmode`.
    fn fiopen(&self) -> u64 {
        const AT_END: u32 = 4;
        const BINARY: u32 = 32;
        const IGNORED: u32 = AT_END | BINARY | 64 | 128;
        let how = self.m.general(RDX) as u32;
        let binary = how & BINARY != 0;
        let mode = match how & !IGNORED {
            1 => [c"r", c"rb"],
            2 | 18 => [c"w", c"wb"],
            8 | 10 => [c"a", c"ab"],
            3 => [c"r+", c"r+b"],
            19 => [c"w+", c"w+b"],
            9 | 11 => [c"a+", c"a+b"],
            _ => {
                set_host_errno(EINVAL);
                return 0;
            }
        }[usize::from(binary)];
        let Some(path) = self.text(RCX, PATH) else { return 0 };
        let at_end = how & AT_END != 0;
        // SAFETY: the promise of `fgo_guest_files_call`; what is closed here was opened here.
        let stream = self.host.alone(|| unsafe {
            if self.owned() {
                let mut stream = self.owned_open(&path, mode);
                if stream != 0 && at_end && fgo_guest_stream_seek(stream as *const Stream, 0, END) != 0 {
                    fgo_guest_stream_close(stream as *const Stream);
                    stream = 0;
                }
                if stream == 0 {
                    self.pass_error();
                }
                return stream;
            }
            let file = fgo_boot_files_open(self.host.files, path.as_ptr(), mode.as_ptr());
            if file.is_null() {
                return 0;
            }
            if at_end && fgo_boot_files_seek(file, 0, END as u32) != 0 {
                fgo_boot_files_close(file);
                return 0;
            }
            fgo_boot_files_transfer_native_file(file) as u64
        });
        self.note(c"fstream open", &path, stream != 0);
        stream
    }
    /// `_sopen_dispatch`: a descriptor, for the game's marker files.
    fn open_descriptor(&self) -> u64 {
        let (to, secure) = (self.stacked(0), self.stacked(1) as c_int);
        let [flags, share, permissions] = [RDX, R8, R9].map(|r| self.m.general(r) as c_int);
        let (mut descriptor, mut error) = (-1, EINVAL);
        if to != 0 {
            error = match self.text(RCX, PATH) {
                // SAFETY: the promise of `fgo_guest_files_call`.
                Some(path) => {
                    self.host.alone(|| unsafe { fgo_boot_files_fd_open(self.host.files, path.as_ptr(), flags, share, permissions, secure, &mut descriptor) })
                }
                None => host_errno(),
            };
        }
        self.log(format_args!(
            "FILES rooted CRT marker open out={to:x} flags={flags:x} share={share:x} mode={permissions:x} secure={secure} fd={descriptor} result={error}"
        ));
        if to != 0 {
            self.m.memory.set(to, descriptor);
        }
        status(error)
    }
    fn close_descriptor(&self) -> u64 {
        // SAFETY: the promise of `fgo_guest_files_call`.
        status(self.host.alone(|| unsafe { fgo_boot_files_fd_close(self.host.files, self.m.general(RCX) as c_int) }))
    }
    fn fclose(&self) -> u64 {
        unsafe extern "C" {
            fn fclose(file: *mut c_void) -> c_int;
        }
        if let Some(stream) = self.stream(RCX) {
            // SAFETY: a live stream, which the game does not use any more.
            return status(self.host.alone(|| unsafe { fgo_guest_stream_close(stream) }));
        }
        status(self.host.alone(|| {
            let Some(file) = self.file(RCX) else { return -1 };
            // SAFETY: a live file of the backend. One that a C++ stream took is still open when its own code calls this: then it
            // is closed here, and the backend is told.
            unsafe {
                let mut result = fgo_boot_files_close(file);
                if result != 0 && host_errno() == EBUSY {
                    result = fclose(self.m.general(RCX) as *mut c_void);
                    if fgo_boot_files_native_closed(file) != 0 {
                        result = -1;
                    }
                }
                result
            }
        }))
    }
    /// The whole block of a read or a write, that `part` moves piece by piece: it takes the offset and the length, and gives how
    /// much was moved. Then how many elements that is.
    fn pieces(&self, mut part: impl FnMut(u64, usize) -> u64) -> u64 {
        let [at, size, count] = [RCX, RDX, R8].map(|r| self.m.general(r));
        if size == 0 || count == 0 {
            return 0;
        }
        let Some(bytes) = size.checked_mul(count).filter(|bytes| at != 0 && at.checked_add(*bytes).is_some()) else {
            set_host_errno(EINVAL);
            return 0;
        };
        let mut done = 0;
        while done < bytes {
            let length = (bytes - done).min(PART as u64);
            let moved = part(at + done, length as usize);
            done += moved;
            if moved != length {
                break;
            }
        }
        done / size
    }
    fn fread(&self) -> u64 {
        if let Some(stream) = self.stream(R9) {
            let [to, size, count] = [RCX, RDX, R8].map(|r| self.m.general(r));
            // SAFETY: a live stream, and the game's own block.
            let read = unsafe { fgo_guest_stream_read(to as *mut u8, usize::MAX, size as usize, count as usize, stream) } as u64;
            self.trace(format_args!("fread stream={stream:p} size={size} count={count} -> {read}"));
            return read;
        }
        let mut data = [0u8; PART];
        self.pieces(|to, length| {
            // SAFETY: a live file, and room for `length` bytes.
            let read = self.host.alone(|| self.file(R9).map_or(0, |file| unsafe { fgo_boot_files_read(file, data.as_mut_ptr().cast(), 1, length as u64) }));
            self.give(to, &data[..read as usize]);
            read
        })
    }
    fn fwrite(&self) -> u64 {
        if let Some(stream) = self.stream(R9) {
            let [from, size, count] = [RCX, RDX, R8].map(|r| self.m.general(r));
            // SAFETY: a live stream, and the game's own block.
            return unsafe { fgo_guest_stream_write(from as *const u8, size as usize, count as usize, stream) } as u64;
        }
        let mut data = [0u8; PART];
        self.pieces(|from, length| {
            self.m.memory.copy(data.as_mut_ptr() as u64, from, length);
            // SAFETY: a live file, and `length` bytes.
            self.host.alone(|| self.file(R9).map_or(0, |file| unsafe { fgo_boot_files_write(file, data.as_ptr().cast(), 1, length as u64) }))
        })
    }
    fn seek(&self, offset: i64) -> u64 {
        let origin = self.m.general(R8) as u32;
        if let Some(stream) = self.stream(RCX) {
            // SAFETY: a live stream.
            return status(unsafe { fgo_guest_stream_seek(stream, offset, origin as c_int) });
        }
        // SAFETY: a live file.
        status(self.host.alone(|| self.file(RCX).map_or(-1, |file| unsafe { fgo_boot_files_seek(file, offset, origin) })))
    }
    fn tell(&self) -> u64 {
        if let Some(stream) = self.stream(RCX) {
            // SAFETY: a live stream.
            let at = unsafe { fgo_guest_stream_tell(stream) };
            return i32::try_from(at).ok().filter(|at| *at >= 0).map_or(FAILED, |at| at as u64);
        }
        // SAFETY: a live file.
        self.host.alone(|| self.file(RCX).map_or(-1, |file| unsafe { fgo_boot_files_tell(file) })) as u64
    }
    /// `GetCurrentDirectoryA`
    fn directory(&self) -> u64 {
        const ROOM: usize = 16384;
        let (capacity, to) = (self.m.general(RCX) as u32, self.m.general(RDX));
        if capacity > i32::MAX as u32 {
            set_host_errno(EINVAL);
            return 0;
        }
        let mut data = [0u8; ROOM];
        let mut needed = 0;
        let place = if to == 0 { std::ptr::null_mut() } else { data.as_mut_ptr().cast() };
        // SAFETY: the promise of `fgo_guest_files_call`; `data` has that much room.
        let result = self.host.alone(|| unsafe { fgo_boot_files_app_directory(self.host.files, place, capacity.min(ROOM as u32).into(), &mut needed) });
        if result != 0 {
            return needed;
        }
        self.give(to, &data[..needed as usize]);
        needed - 1
    }
    fn find_first(&self) -> u64 {
        let (pattern, to) = (self.text(RCX, PATH), self.m.general(RDX));
        let (Some(pattern), true) = (pattern, to != 0) else {
            if to == 0 {
                set_host_errno(EINVAL);
            }
            return NO_SEARCH;
        };
        let mut record = [0; FIND_BYTES];
        // SAFETY: the promise of `fgo_guest_files_call`.
        let search = self.host.alone(|| unsafe { fgo_boot_file_find_first(self.host.searches, pattern.as_ptr(), &mut record, FIND_BYTES as u64) });
        if search != NO_SEARCH {
            self.give(to, &record);
        }
        search
    }
    fn find_next(&self) -> u64 {
        let to = self.m.general(RDX);
        if to == 0 {
            set_host_errno(EINVAL);
            return FAILED;
        }
        let mut record = [0; FIND_BYTES];
        // SAFETY: the promise of `fgo_guest_files_call`.
        let result = self.host.alone(|| unsafe { fgo_boot_file_find_next(self.host.searches, self.m.general(RCX), &mut record, FIND_BYTES as u64) });
        if result == 0 {
            self.give(to, &record);
        }
        status(result)
    }
    /// By the number of the header; none: the run cannot go on.
    fn serve(&self, call: u32) -> Option<u64> {
        Some(match call {
            0 => self.stat(),
            1 => self.change(fgo_boot_files_mkdir),
            2 => self.change(fgo_boot_files_remove),
            3 => self.change(fgo_boot_files_rmdir),
            4 => self.rename(),
            5 => return self.replace(),
            6 => self.fopen(),
            7 => self.fopen_s(),
            8 => self.fiopen(),
            9 => self.open_descriptor(),
            10 => self.close_descriptor(),
            11 => self.fclose(),
            12 => self.fread(),
            13 => self.fwrite(),
            14 => self.seek((self.m.general(RDX) as i32).into()),
            15 => self.seek(self.m.general(RDX) as i64),
            16 => self.tell(),
            17 => self.directory(),
            18 => self.find_first(),
            19 => self.find_next(),
            // SAFETY: the promise of `fgo_guest_files_call`.
            20 => status(self.host.alone(|| unsafe { fgo_boot_file_find_close(self.host.searches, self.m.general(RCX)) })),
            _ => return None,
        })
    }
}

/// # Safety
/// The calling thread's state, with a stack and addresses of the game; a host whose functions can be called with that thread, and
/// whose files and searches stay for the whole call.
#[unsafe(no_mangle)]
unsafe extern "C" fn fgo_guest_files_call(call: u32, cpu: *mut Cpu, thread: *mut c_void, host: *const Host) -> u32 {
    // SAFETY: the caller's.
    let served = unsafe { Call { m: Machine::new(cpu), host: &*host, thread } };
    match served.serve(call) {
        Some(result) => {
            served.m.set_general(RAX, result);
            1
        }
        None => 0,
    }
}
