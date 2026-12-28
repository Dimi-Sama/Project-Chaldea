//! The game's Win32 file handles, global memory blocks and sort (contract: `src/guest/boot/executor/guest_handles.h`).
//!
//! The game's resource reader opens its files to be read only, and reads at a position with a record that has an event. Such a
//! read is complete when the call returns: the record is filled, the event signalled. A handle is a number of ours, never one
//! of the system.
use super::{
    eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX},
    memory::fgo_boot_memory_write_bytes,
};
use crate::{
    Status,
    boot_files::{FileInfo, Files, OpenFile, ffi::*, host_errno},
};
use std::{
    alloc::{Layout, alloc, alloc_zeroed, dealloc},
    collections::BTreeMap,
    ffi::{CString, c_char, c_void},
    sync::{
        Mutex, MutexGuard, PoisonError,
        atomic::{AtomicU32, Ordering::Relaxed},
    },
};

/// The first handle; the others follow, 4 apart, in a range where the system has none.
const FIRST: u64 = 0x7e5a_0000_0000;
const RANGE: u64 = 1 << 32;
const PATH: usize = 4096;
const PART: usize = 65536;
/// How many opened files the log still gets.
static TO_LOG: AtomicU32 = AtomicU32::new(200);

/* what CreateFileA is asked */
const GENERIC_READ: u32 = 0x8000_0000;
const OPEN_EXISTING: u32 = 3;
/// `FILE_FLAG_OVERLAPPED`, `FILE_FLAG_SEQUENTIAL_SCAN` and `FILE_ATTRIBUTE_NORMAL`
const FLAGS: u32 = 0x4800_0080;
const INVALID_HANDLE: u64 = u64::MAX;
/* the errors of Windows */
const FILE_NOT_FOUND: u32 = 2;
const ACCESS_DENIED: u32 = 5;
const BAD_HANDLE: u32 = 6;
const HANDLE_EOF: u32 = 38;
const INVALID_PARAMETER: u32 = 87;
const INVALID_NAME: u32 = 123;
const NEGATIVE_SEEK: u32 = 131;
const IO_INCOMPLETE: u32 = 996;
/// The status of a read at the end of the file, in its record.
const END_OF_FILE: u64 = 0xc000_0011;
const EACCES: i32 = 13;
const ZEROED: u32 = 0x40;

struct Open {
    file: *mut OpenFile,
    bytes: u64,
    position: u64,
}
/// `fgo_guest_handles`: a handle is a place here, which none gets again. None: closed.
#[derive(Default)]
pub struct Handles(Mutex<Vec<Option<Open>>>);
fn locked<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}
fn token(handle: u64) -> bool {
    (FIRST..FIRST + RANGE).contains(&handle)
}
fn place(all: &mut [Option<Open>], handle: u64) -> Option<&mut Option<Open>> {
    (token(handle) && handle.is_multiple_of(4)).then(|| all.get_mut(((handle - FIRST) / 4) as usize)).flatten()
}

/// The blocks that the game has, and their size.
static BLOCKS: Mutex<BTreeMap<u64, u64>> = Mutex::new(BTreeMap::new());
fn block(bytes: u64) -> Option<Layout> {
    Layout::from_size_align(usize::try_from(bytes.max(1)).ok()?, 16).ok()
}

/// `fgo_guest_handles_host`
#[repr(C)]
pub struct Host {
    handles: *const Handles,
    files: *mut Files,
    lock: unsafe extern "C" fn(*mut c_void, u32),
    context: *mut c_void,
    log: unsafe extern "C" fn(*mut c_void, *const c_char),
    last_error: unsafe extern "C" fn(u32),
    signal: unsafe extern "C" fn(u64) -> u32,
    compare: unsafe extern "C" fn(*mut c_void, *mut c_void, u64, u64, u64) -> i32,
}
/// Why the run cannot go on, by the number of the header.
#[derive(Clone, Copy)]
enum Trouble {
    OtherOpen = 1,
    Unknown = 2,
    NoEvent = 3,
    NoMemoryThere = 4,
    Moveable = 5,
    BadSort = 6,
}
/// The game's answer. An error of Windows is not a trouble: it is in `last_error`.
type Answer = Result<u64, Trouble>;

struct Call<'a> {
    m: Machine,
    host: &'a Host,
    handles: &'a Handles,
    thread: *mut c_void,
}
impl Call<'_> {
    /// Does it with the lock of the backend.
    fn alone<T>(&self, act: impl FnOnce(&mut Vec<Option<Open>>) -> T) -> T {
        // SAFETY: the promise of `fgo_guest_handles_call`.
        unsafe { (self.host.lock)(self.host.context, 1) };
        let result = act(&mut locked(&self.handles.0));
        // SAFETY: the same.
        unsafe { (self.host.lock)(self.host.context, 0) };
        result
    }
    /// The answer, with the error that goes with it.
    fn with(&self, error: u32, answer: u64) -> u64 {
        // SAFETY: the promise of `fgo_guest_handles_call`.
        unsafe { (self.host.last_error)(error) };
        answer
    }
    /// The fifth argument and the ones after it.
    fn stacked(&self, i: u64) -> u64 {
        self.m.memory.get(self.m.stack() + 0x20 + 8 * i)
    }

    /// `CreateFileA`
    fn open(&self) -> Answer {
        let at = self.m.general(RCX);
        let name: Vec<u8> = if at == 0 { Vec::new() } else { self.m.memory.text(at).take(PATH).collect() };
        if at == 0 || name.len() == PATH {
            return Ok(self.with(INVALID_NAME, INVALID_HANDLE));
        }
        let (access, how, flags) = (self.m.general(RDX) as u32, self.stacked(0) as u32, self.stacked(1) as u32);
        if access != GENERIC_READ || how != OPEN_EXISTING || flags & !FLAGS != 0 {
            return Err(Trouble::OtherOpen);
        }
        let name = CString::new(name).unwrap_or_default();
        let handle = self.alone(|all| {
            let mut info = FileInfo::default();
            // SAFETY: the promise of `fgo_guest_handles_call`.
            let file = unsafe {
                if fgo_boot_files_stat(self.host.files, name.as_ptr(), &mut info) != 0 {
                    None
                } else {
                    Some(fgo_boot_files_open(self.host.files, name.as_ptr(), c"rb".as_ptr())).filter(|f| !f.is_null())
                }
            };
            let file = file.ok_or_else(host_errno)?;
            all.push(Some(Open { file, bytes: info.bytes, position: 0 }));
            Ok(FIRST + 4 * (all.len() as u64 - 1))
        });
        if TO_LOG.try_update(Relaxed, Relaxed, |left| left.checked_sub(1)).is_ok() {
            let text = format!("FS CreateFileA \"{}\" flags={flags:x} -> {}", name.to_string_lossy(), if handle.is_ok() { "opened" } else { "not found" });
            // SAFETY: the promise of `fgo_guest_handles_call`.
            unsafe { (self.host.log)(self.thread, CString::new(text).unwrap_or_default().as_ptr()) };
        }
        Ok(match handle {
            Ok(handle) => self.with(0, handle),
            Err(EACCES) => self.with(ACCESS_DENIED, INVALID_HANDLE),
            Err(_) => self.with(FILE_NOT_FOUND, INVALID_HANDLE),
        })
    }
    /// How many bytes there were at `from`, up to `bytes`; with the lock.
    fn fetch(&self, open: &mut Open, from: u64, to: u64, bytes: u64) -> Result<u64, Trouble> {
        let mut done = 0;
        let mut data = [0u8; PART];
        // SAFETY: the promise of `fgo_guest_handles_call`: it is open.
        if unsafe { fgo_boot_files_seek(open.file, from as i64, 0) } != 0 {
            return Ok(0);
        }
        while done < bytes {
            let part = (bytes - done).min(PART as u64);
            // SAFETY: the same; the part fits.
            let got = unsafe { fgo_boot_files_read(open.file, data.as_mut_ptr().cast(), 1, part) };
            for (i, piece) in data[..got as usize].chunks(16).enumerate() {
                let to = (to + done + 16 * i as u64) as *mut u8;
                // SAFETY: the memory that the game gave for it.
                if unsafe { fgo_boot_memory_write_bytes(to, piece.as_ptr(), piece.len() as u32) } != Status::Ok {
                    return Err(Trouble::NoMemoryThere);
                }
            }
            done += got;
            if got != part {
                break;
            }
        }
        open.position = from + done;
        Ok(done)
    }
    /// `ReadFile`, with an `OVERLAPPED` or from where the last one ended.
    fn read(&self) -> Answer {
        let [handle, to, count] = [RCX, RDX, R9].map(|r| self.m.general(r));
        let (bytes, record) = (self.m.general(R8) as u32, self.stacked(0));
        let at = (record != 0).then(|| self.m.memory.get::<u64>(record + 0x10));
        let done = self.alone(|all| {
            let open = place(all, handle).and_then(Option::as_mut).ok_or(Trouble::Unknown)?;
            if to == 0 && bytes != 0 {
                return Ok(None);
            }
            if bytes == 0 {
                return Ok(Some(0));
            }
            self.fetch(open, at.unwrap_or(open.position), to, bytes.into()).map(Some)
        })?;
        let Some(done) = done else { return Ok(self.with(INVALID_PARAMETER, 0)) };
        if count != 0 {
            self.m.memory.set(count, done as u32);
        }
        if record != 0 {
            let end = bytes != 0 && done == 0;
            self.m.memory.set(record, if end { END_OF_FILE } else { 0 });
            self.m.memory.set(record + 8, done);
            let event = self.m.memory.get(record + 0x18);
            // SAFETY: the promise of `fgo_guest_handles_call`.
            if event != 0 && unsafe { (self.host.signal)(event) } == 0 {
                return Err(Trouble::NoEvent);
            }
            if end {
                return Ok(self.with(HANDLE_EOF, 0));
            }
        }
        Ok(self.with(0, 1))
    }
    /// `GetOverlappedResult`
    fn result(&self) -> u64 {
        let [handle, record, count] = [RCX, RDX, R8].map(|r| self.m.general(r));
        if self.file(handle, |_| ()).is_none() || record == 0 || count == 0 {
            return self.with(BAD_HANDLE, 0);
        }
        let status: u64 = self.m.memory.get(record);
        self.m.memory.set(count, self.m.memory.get::<u64>(record + 8) as u32);
        match status {
            0 => self.with(0, 1),
            END_OF_FILE => self.with(HANDLE_EOF, 0),
            _ => self.with(IO_INCOMPLETE, 0),
        }
    }
    fn file<T>(&self, handle: u64, ask: impl FnOnce(&mut Open) -> T) -> Option<T> {
        self.alone(|all| place(all, handle).and_then(Option::as_mut).map(ask))
    }
    /// `GetFileSizeEx`
    fn size_ex(&self) -> u64 {
        let to = self.m.general(RDX);
        let Some(bytes) = self.file(self.m.general(RCX), |f| f.bytes).filter(|_| to != 0) else { return self.with(BAD_HANDLE, 0) };
        self.m.memory.set(to, bytes);
        self.with(0, 1)
    }
    /// `GetFileSize`: the low half is the answer, the high one goes to memory.
    fn size(&self) -> u64 {
        let to = self.m.general(RDX);
        let Some(bytes) = self.file(self.m.general(RCX), |f| f.bytes) else { return self.with(BAD_HANDLE, u32::MAX.into()) };
        if to != 0 {
            self.m.memory.set(to, (bytes >> 32) as u32);
        }
        self.with(0, bytes & u64::from(u32::MAX))
    }
    /// `SetFilePointerEx`
    fn seek(&self) -> u64 {
        let (distance, to) = (self.m.general(RDX) as i64, self.m.general(R8));
        let from: fn(&Open) -> u64 = match self.m.general(R9) as u32 {
            0 => |_| 0,
            1 => |f| f.position,
            2 => |f| f.bytes,
            _ => return self.with(BAD_HANDLE, 0),
        };
        let moved = self.file(self.m.general(RCX), |f| {
            let position = u64::try_from((from(f) as i64).wrapping_add(distance)).ok()?;
            f.position = position;
            Some(position)
        });
        match moved {
            None => self.with(BAD_HANDLE, 0),
            Some(None) => self.with(NEGATIVE_SEEK, 0),
            Some(Some(position)) => {
                if to != 0 {
                    self.m.memory.set(to, position);
                }
                self.with(0, 1)
            }
        }
    }

    /// `GlobalAlloc`, of blocks that do not move.
    fn global_alloc(&self) -> Answer {
        let (flags, bytes) = (self.m.general(RCX) as u32, self.m.general(RDX));
        if flags & !ZEROED != 0 {
            return Err(Trouble::Moveable);
        }
        // SAFETY: at least one byte.
        let at = block(bytes).map_or(0, |b| unsafe { if flags & ZEROED != 0 { alloc_zeroed(b) } else { alloc(b) } } as u64);
        if at != 0 {
            locked(&BLOCKS).insert(at, bytes);
        }
        Ok(at)
    }
    /// `GlobalFree`: 0, or what it was given when that is not a block.
    fn global_free(&self) -> u64 {
        let at = self.m.general(RCX);
        let Some(layout) = locked(&BLOCKS).remove(&at).and_then(block) else { return at };
        // SAFETY: made by `global_alloc` with this size, and no longer in the list.
        unsafe { dealloc(at as *mut u8, layout) };
        0
    }
    fn global_size(&self) -> u64 {
        locked(&BLOCKS).get(&self.m.general(RCX)).copied().unwrap_or(0)
    }

    /// `qsort`, by merging runs that double each time. The game's function may end the run, and this one with it, by a jump:
    /// only then the copy is not given back, and there is nothing else to give back.
    fn sort(&self) -> Result<(), Trouble> {
        let [base, count, size, function] = [RCX, RDX, R8, R9].map(|r| self.m.general(r));
        if count < 2 || size == 0 {
            return Ok(());
        }
        let layout = count.checked_mul(size).and_then(block).filter(|_| base != 0 && function != 0).ok_or(Trouble::BadSort)?;
        // SAFETY: at least one byte.
        let copy = unsafe { alloc(layout) } as u64;
        if copy == 0 {
            return Err(Trouble::BadSort);
        }
        let (mut from, mut to, mut width) = (base, copy, 1);
        while width < count {
            let mut low = 0;
            while low < count {
                let (middle, high) = ((low + width).min(count), (low + 2 * width).min(count));
                self.merge(function, size, (from, to), (low, middle, high));
                low = high;
            }
            (from, to) = (to, from);
            width *= 2;
        }
        if from != base {
            self.m.memory.copy(base, from, layout.size());
        }
        // SAFETY: from above.
        unsafe { dealloc(copy as *mut u8, layout) };
        Ok(())
    }
    /// Two runs of `from`, low..middle and middle..high, into one of `to`. Of two that are equal, the first stays first.
    fn merge(&self, function: u64, size: u64, (from, to): (u64, u64), (low, middle, high): (u64, u64, u64)) {
        let (mut a, mut b, mut out) = (low, middle, to + low * size);
        let mut take = |i: u64, n: u64| {
            self.m.memory.copy(out, from + i * size, (n * size) as usize);
            out += n * size;
        };
        while a < middle && b < high {
            // SAFETY: the promise of `fgo_guest_handles_call`.
            let order = unsafe { (self.host.compare)(self.m.cpu().cast(), self.thread, function, from + b * size, from + a * size) };
            let next = if order < 0 { &mut b } else { &mut a };
            take(*next, 1);
            *next += 1;
        }
        take(a, middle - a);
        take(b, high - b);
    }
    /// By the number of the header.
    fn serve(&self, call: u32) -> Result<(), Trouble> {
        let answer = match call {
            0 => self.open()?,
            1 => self.read()?,
            2 => self.result(),
            3 => self.size_ex(),
            4 => self.size(),
            5 => self.seek(),
            6 => self.global_alloc()?,
            7 => self.global_free(),
            8 => self.global_size(),
            _ => return self.sort(),
        };
        self.m.set_general(RAX, answer);
        Ok(())
    }
}

mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_handles_create() -> *mut Handles {
        Box::into_raw(Box::default())
    }
    fn close(open: Open) {
        // SAFETY: it was open, and is in the list no more.
        unsafe { fgo_boot_files_close(open.file) };
    }
    /// # Safety
    /// From `fgo_guest_handles_create`, or null; nobody uses it any more; the backend is still there, and its lock taken.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_handles_destroy(handles: *mut Handles) {
        if !handles.is_null() {
            // SAFETY: the caller's.
            let handles = unsafe { Box::from_raw(handles) };
            locked(&handles.0).drain(..).flatten().for_each(close);
        }
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_handles_token(handle: u64) -> u32 {
        token(handle).into()
    }
    /// # Safety
    /// From `fgo_guest_handles_create`; the backend's lock is taken.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_handles_close(handles: *const Handles, handle: u64) -> u32 {
        // SAFETY: the caller's.
        let open = place(&mut locked(unsafe { &(*handles).0 }), handle).and_then(Option::take);
        open.map(close).is_some().into()
    }
    /// # Safety
    /// The calling thread's state, with addresses of the game; a host whose list and backend are there, and whose functions can
    /// be called.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_handles_call(call: u32, cpu: *mut Cpu, thread: *mut c_void, host: *const Host) -> u32 {
        // SAFETY: the caller's.
        let served = unsafe { Call { m: Machine::new(cpu), host: &*host, handles: &*(*host).handles, thread } };
        served.serve(call).map_or_else(|trouble| trouble as u32, |()| 0)
    }
}
