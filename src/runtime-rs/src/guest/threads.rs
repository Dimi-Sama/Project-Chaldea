//! The game's calls on its threads and events (contract: `src/guest/boot/executor/guest_threads.h`).
//!
//! A thread that the game starts is one of `workers`; its handle is the worker's address. Every wait is cut in slices, so that
//! the end of the run is seen. Only the kinds of waits and calls that the game makes are served.
use super::{
    eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX},
    memory::{fgo_boot_memory_read_bytes, fgo_boot_memory_write_bytes},
    sync,
    workers::{Host as Workers, Snapshot, Worker, ffi::*},
};
use crate::{Status, host::monotonic_ns};
use std::{
    ffi::{CStr, c_char, c_void},
    ptr::null,
    sync::atomic::{AtomicBool, Ordering::SeqCst},
};

const SLICE_MS: u32 = 100;
const FOREVER: u32 = u32::MAX;
/// `MAXIMUM_WAIT_OBJECTS`
const MOST_HANDLES: usize = 64;
/* the results of a wait */
const DONE: u32 = 0;
const TIMED_OUT: u32 = 258;
const FAILED: u32 = u32::MAX;
const INVALID_HANDLE: u32 = 6;
/// `_Thrd_t`: a handle, and the number of the system's thread.
type Thread = [u64; 2];

#[cfg(windows)]
mod system {
    #[link(name = "kernel32")]
    unsafe extern "system" {
        pub fn WaitForSingleObjectEx(handle: u64, milliseconds: u32, alertable: i32) -> u32;
        pub fn WaitForMultipleObjects(count: u32, handles: *const u64, all: i32, milliseconds: u32) -> u32;
        pub safe fn GetLastError() -> u32;
    }
}

/// `fgo_guest_threads_host`
#[repr(C)]
pub struct Host {
    workers: *const Workers,
    create: unsafe extern "C" fn(*mut c_void, *mut c_void, u64, u64) -> *const Worker,
    find: unsafe extern "C" fn(u64, *mut *const AtomicBool) -> *const Worker,
    stopping: unsafe extern "C" fn(u32) -> u32,
    joining: unsafe extern "C" fn(*mut c_void, *const Worker, u32, u32),
    close_file: unsafe extern "C" fn(u64, *mut u32) -> u32,
    system: unsafe extern "C" fn(u32, u64, u32) -> u64,
    last_error: unsafe extern "C" fn(u32),
    owned_runtime: u32,
    zero: u32,
}
/// `fgo_guest_threads_stop`
#[repr(C)]
pub struct Stop {
    kind: u32,
    zero: u32,
    symbol: *const c_char,
    reason: *const c_char,
    detail: u64,
}
fn because(reason: &'static CStr, detail: u64) -> Stop {
    Stop { kind: 0, zero: 0, symbol: null(), reason: reason.as_ptr(), detail }
}
/// A call that means nothing for a thread of ours.
fn meaningless(call: &'static CStr) -> Stop {
    Stop { kind: 1, symbol: call.as_ptr(), ..because(c"", 0) }
}
type Done<T = ()> = Result<T, Stop>;

/// A thread that the game started.
struct Started<'a> {
    worker: *const Worker,
    /// The game closed its handle, or joined it.
    closed: &'a AtomicBool,
}
/// How long a wait still has.
struct Clock {
    left: u32,
    until: u64,
}
impl Clock {
    fn new(milliseconds: u32) -> Self {
        Self { left: milliseconds, until: monotonic_ns().wrapping_add(u64::from(milliseconds) * 1_000_000) }
    }
    fn slice(&self) -> u32 {
        self.left.min(SLICE_MS)
    }
    /// Whether there is no time left.
    fn over(&mut self) -> bool {
        if self.left != FOREVER {
            let now = monotonic_ns();
            self.left = if now >= self.until { 0 } else { (self.until - now).div_ceil(1_000_000) as u32 };
        }
        self.left == 0
    }
}
struct Call<'a> {
    m: Machine,
    host: &'a Host,
    thread: *mut c_void,
}
impl Call<'_> {
    fn argument(&self, register: usize) -> u64 {
        self.m.general(register)
    }
    fn answer(&self, value: impl Into<u64>) -> Done {
        self.m.set_general(RAX, value.into());
        Ok(())
    }
    fn last_error(&self, error: u32) {
        // SAFETY: the promise of `fgo_guest_threads_call`; here and below.
        unsafe { (self.host.last_error)(error) }
    }
    fn go_on(&self, in_game: bool, reason: &'static CStr) -> Done {
        // SAFETY: see `last_error`.
        if unsafe { (self.host.stopping)(in_game.into()) } != 0 { Err(because(reason, 0)) } else { Ok(()) }
    }
    fn find(&self, handle: u64) -> Option<Started<'_>> {
        let mut closed = null();
        // SAFETY: see `last_error`; the byte is the worker's, and stays as long as it does.
        unsafe {
            let worker = (self.host.find)(handle, &mut closed);
            (!worker.is_null()).then(|| Started { worker, closed: &*closed })
        }
    }
    fn look(&self, worker: *const Worker) -> Snapshot {
        let mut now = Snapshot::default();
        // SAFETY: one of the host's workers.
        unsafe { fgo_boot_worker_snapshot_read(self.host.workers, worker, &mut now) };
        now
    }
    /// Its state after that time, or when it has ended.
    fn join_for(&self, worker: *const Worker, milliseconds: u32, now: &mut Snapshot) -> Status {
        // SAFETY: the same.
        unsafe { fgo_boot_worker_join(self.host.workers, worker, milliseconds, now) }
    }
    fn create(&self, entry: u64, argument: u64) -> (*const Worker, u32) {
        // SAFETY: see `last_error`. When it does not return, nothing here is lost.
        let worker = unsafe { (self.host.create)(self.m.cpu().cast(), self.thread, entry, argument) };
        (worker, self.look(worker).host_thread_id)
    }

    /// `_Thrd_start`
    fn start(&self) -> Done {
        let to = self.argument(RCX);
        if to == 0 {
            return Err(because(c"_Thrd_start null output", 0));
        }
        let (worker, id) = self.create(self.argument(RDX), self.argument(R8));
        let thread: Thread = [worker as u64, id.into()];
        // SAFETY: the game's room for it.
        if unsafe { fgo_boot_memory_write_bytes(to as *mut u8, thread.as_ptr().cast(), size_of::<Thread>() as u32) } != Status::Ok {
            return Err(because(c"_Thrd_start output write failed", to));
        }
        self.answer(0u32)
    }
    /// `_beginthreadex`, as the game calls it: no attributes, the usual stack, running at once.
    fn begin(&self) -> Done {
        let flags: u32 = self.m.memory.get(self.m.stack() + 0x20);
        let to: u64 = self.m.memory.get(self.m.stack() + 0x28);
        if self.argument(RCX) != 0 || flags != 0 {
            return Err(because(c"_beginthreadex security/flags unsupported", flags.into()));
        }
        let stack = self.argument(RDX) as u32;
        if stack != 0 {
            return Err(because(c"nondefault guest stack request needs explicit allocation policy", stack.into()));
        }
        let (worker, id) = self.create(self.argument(R8), self.argument(R9));
        if to != 0 {
            self.m.memory.set(to, id);
        }
        self.answer(worker as u64)
    }
    /// `_Thrd_join`
    fn join(&self) -> Done {
        let mut thread: Thread = [0; 2];
        // SAFETY: the game's record of it.
        if unsafe { fgo_boot_memory_read_bytes(self.argument(RCX) as *const u8, thread.as_mut_ptr().cast(), size_of::<Thread>() as u32) } != Status::Ok {
            return Err(because(c"_Thrd_join ABI span", 0));
        }
        let Some(t) = self.find(thread[0]).filter(|t| !t.closed.load(SeqCst)) else {
            return Err(because(c"_Thrd_join unknown handle", 0));
        };
        // SAFETY: see `last_error`.
        let tell = |phase, status: Status| unsafe { (self.host.joining)(self.thread, t.worker, phase, status as u32) };
        let mut now = self.look(t.worker);
        tell(0, Status::Ok);
        let status = loop {
            if now.joined == 0 {
                self.go_on(false, c"cooperative _Thrd_join stop")?;
            }
            let status = self.join_for(t.worker, SLICE_MS, &mut now);
            if !matches!(status, Status::Ok | Status::Unavailable) {
                return Err(because(c"_Thrd_join unavailable", 0));
            }
            if now.joined != 0 {
                break status;
            }
            tell(1, status);
        };
        let code = self.argument(RDX);
        if code != 0 {
            self.m.memory.set(code, now.exit_code);
        }
        t.closed.store(true, SeqCst);
        self.answer(0u32)?;
        tell(2, status);
        Ok(())
    }

    /// One slice of a wait, and the error that goes with its result.
    fn events(&self, handles: &[u64], all: bool, alertable: bool, milliseconds: u32) -> (u32, u32) {
        #[cfg(windows)]
        if self.host.owned_runtime == 0 {
            // SAFETY: the system looks at the handles, whatever they are.
            return unsafe {
                let result = match handles {
                    [one] if !all => system::WaitForSingleObjectEx(*one, milliseconds, alertable.into()),
                    _ => system::WaitForMultipleObjects(handles.len() as u32, handles.as_ptr(), all.into(), milliseconds),
                };
                (result, system::GetLastError())
            };
        }
        let _ = alertable; /* nothing is ever queued for a thread of the game */
        // SAFETY: that many handles.
        let result = unsafe { sync::fgo_guest_event_wait(handles.len() as u32, handles.as_ptr(), all, milliseconds) };
        (result, if result == FAILED { INVALID_HANDLE } else { 0 })
    }
    /// `WaitForSingleObject`
    fn wait(&self) -> Done {
        let (handle, milliseconds) = (self.argument(RCX), self.argument(RDX) as u32);
        if let Some(t) = self.find(handle) {
            return self.wait_thread(&t, milliseconds);
        }
        let mut clock = Clock::new(milliseconds);
        loop {
            self.go_on(false, c"cooperative native event wait stop")?;
            let (result, error) = self.events(&[handle], false, false, clock.slice());
            if result != TIMED_OUT || clock.over() {
                if result == FAILED {
                    self.last_error(error);
                }
                return self.answer(result);
            }
        }
    }
    fn wait_thread(&self, t: &Started, milliseconds: u32) -> Done {
        if t.closed.load(SeqCst) {
            self.last_error(INVALID_HANDLE);
            return self.answer(FAILED);
        }
        let mut now = self.look(t.worker);
        let mut clock = Clock::new(milliseconds);
        while now.joined == 0 {
            self.go_on(false, c"cooperative worker wait stop")?;
            let status = self.join_for(t.worker, clock.slice(), &mut now);
            if now.joined != 0 {
                break;
            }
            if status != Status::Unavailable {
                return self.answer(FAILED);
            }
            if clock.over() {
                return self.answer(TIMED_OUT);
            }
        }
        self.answer(DONE)
    }
    /// `WaitForSingleObjectEx`. Outside the game's code, as while it starts, such a wait goes on when the run ends.
    fn wait_ex(&self) -> Done {
        let (handle, milliseconds, alertable) = (self.argument(RCX), self.argument(RDX) as u32, self.argument(R8) as u32 != 0);
        match self.find(handle) {
            Some(_) if alertable => Err(meaningless(c"WaitForSingleObjectEx-alertable")),
            Some(t) => self.wait_thread(&t, milliseconds),
            None => self.wait_events(&[handle], false, alertable, milliseconds, c"cooperative native alertable event wait stop"),
        }
    }
    /// `WaitForMultipleObjects`, for events only.
    fn wait_many(&self) -> Done {
        let missing = |reason| Stop { kind: 2, symbol: c"C08.WaitForMultipleObjects.handle-span".as_ptr(), ..because(reason, 0) };
        let count = self.argument(RCX) as u32 as usize;
        if !(1..=MOST_HANDLES).contains(&count) {
            return Err(missing(c"multiple wait count/handle-array span unsupported"));
        }
        let mut handles = [0u64; MOST_HANDLES];
        let handles = &mut handles[..count];
        for (i, handle) in handles.iter_mut().enumerate() {
            let at = self.argument(RDX).wrapping_add(8 * i as u64);
            // SAFETY: the game's list.
            if unsafe { fgo_boot_memory_read_bytes(at as *const u8, (&raw mut *handle).cast(), 8) } != Status::Ok {
                return Err(missing(c"multiple wait handle-array element span unsupported"));
            }
        }
        if handles.iter().any(|h| self.find(*h).is_some()) {
            return Err(meaningless(c"WaitForMultipleObjects"));
        }
        let (all, milliseconds) = (self.argument(R8) as u32 != 0, self.argument(R9) as u32);
        self.wait_events(handles, all, false, milliseconds, c"cooperative native multiple-event wait stop")
    }
    fn wait_events(&self, handles: &[u64], all: bool, alertable: bool, milliseconds: u32, reason: &'static CStr) -> Done {
        let mut clock = Clock::new(milliseconds);
        loop {
            self.go_on(true, reason)?;
            let (result, error) = self.events(handles, all, alertable, clock.slice());
            if result != TIMED_OUT || clock.over() {
                self.last_error(error);
                return self.answer(result);
            }
        }
    }

    /// For a thread of ours; `failed`: the answer for a closed one.
    fn change(&self, failed: u32, name: &'static CStr, act: impl FnOnce(*const Worker, u32) -> (Status, u32, u32)) -> Option<Done> {
        let t = self.find(self.argument(RCX))?;
        if t.closed.load(SeqCst) {
            self.last_error(INVALID_HANDLE);
            return Some(self.answer(failed));
        }
        let (status, result, error) = act(t.worker, self.argument(RDX) as u32);
        if !matches!(status, Status::Ok | Status::DriverError) {
            return Some(Err(meaningless(name)));
        }
        self.last_error(error);
        Some(self.answer(result))
    }
    fn system(&self, what: u32) -> Done {
        // SAFETY: see `last_error`.
        self.answer(unsafe { (self.host.system)(what, self.argument(RCX), self.argument(RDX) as u32) })
    }
    /// `SetThreadPriority`
    fn priority(&self) -> Done {
        let ours = self.change(0, c"SetThreadPriority", |worker, priority| {
            let (mut result, mut error) = (0, 0);
            // SAFETY: one of the host's workers.
            let status = unsafe { fgo_boot_worker_set_priority(self.host.workers, worker, priority as i32, &mut result, &mut error) };
            (status, result as u32, error)
        });
        ours.unwrap_or_else(|| self.system(0))
    }
    /// `SetThreadIdealProcessor`
    fn processor(&self) -> Done {
        let ours = self.change(u32::MAX, c"SetThreadIdealProcessor", |worker, processor| {
            let (mut before, mut error) = (u32::MAX, 0);
            // SAFETY: one of the host's workers.
            let status = unsafe { fgo_boot_worker_set_ideal_processor(self.host.workers, worker, processor, &mut before, &mut error) };
            (status, before, error)
        });
        ours.unwrap_or_else(|| self.system(1))
    }
    /// `CloseHandle`: of a file, an event, a thread, or something of the system. A thread goes on after it.
    fn close(&self) -> Done {
        let handle = self.argument(RCX);
        let mut closed = 0;
        // SAFETY: see `last_error`.
        if unsafe { (self.host.close_file)(handle, &mut closed) } != 0 {
            return self.answer(closed);
        }
        if self.host.owned_runtime != 0 && sync::fgo_guest_event_exists(handle) {
            return self.answer(sync::fgo_guest_event_close(handle));
        }
        match self.find(handle) {
            Some(t) => self.answer(!t.closed.swap(true, SeqCst)),
            None => self.system(2),
        }
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// The calling thread's state, with addresses of the game; a host whose workers are there and whose functions can be called;
    /// room for the reason. Two of the functions may not return: `create`, and what the game's memory does when it is not there.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_threads_call(call: u32, cpu: *mut Cpu, thread: *mut c_void, host: *const Host, why: *mut Stop) -> u32 {
        // SAFETY: the caller's.
        let c = unsafe { Call { m: Machine::new(cpu), host: &*host, thread } };
        let served = match call {
            0 => c.start(),
            1 => c.begin(),
            2 => c.join(),
            3 => c.wait(),
            4 => c.wait_ex(),
            5 => c.wait_many(),
            6 => c.priority(),
            7 => c.processor(),
            _ => c.close(),
        };
        match served {
            Ok(()) => 1,
            Err(stop) => {
                // SAFETY: the same.
                unsafe { why.write(stop) };
                0
            }
        }
    }
}
