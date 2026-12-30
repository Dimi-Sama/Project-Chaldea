//! The threads that the game makes (contract: `src/guest/boot/worker_host.h`): each waits at its door until it is started, is
//! asked to stop and never killed, and all are joined before anything that they use goes away.
//!
//! What a thread runs is C++ and may throw. That is caught in C++ too (`worker_host_rust.cpp`), which gives its two functions
//! to `fgo_boot_worker_host_create_with`.
use super::thread_id;
use crate::Status;
use std::{
    cell::Cell,
    ffi::c_void,
    ptr,
    sync::{
        Condvar, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, Ordering},
    },
    time::{Duration, Instant},
};

const CAPACITY: usize = 512;
const LONGEST: u32 = 60_000;
const MIB: u64 = 1 << 20;
/* fgo_boot_worker_event.event */
const READY: u32 = 1;
const ENTERED: u32 = 2;
const EXITED: u32 = 3;
const STOP_REQUESTED: u32 = 4;
const JOINED: u32 = 5;
/* Windows' errors, also where the system is another */
const INVALID_HANDLE: u32 = 6;

/// `fgo_boot_worker_desc`. The callbacks are given back to the C++ side as they are.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Description {
    version: u32,
    atomic_contract_ready: u32,
    creator_rva: u32,
    entry_rva: u32,
    guest_stack_bytes: u64,
    host_stack_reserve_bytes: u64,
    entry: *const c_void,
    entry_user: *mut c_void,
    observe: *const c_void,
    observer_user: *mut c_void,
}
/// `fgo_boot_worker_event`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Event {
    version: u32,
    event: u32,
    creator_rva: u32,
    entry_rva: u32,
    host_thread_id: u32,
    zero: u32,
    worker_id: u64,
    entry_executed: u32,
    exit_code: u32,
    callback_exception: u32,
    zero_2: u32,
}
/// `fgo_boot_worker_snapshot`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Snapshot {
    version: u32,
    host_ready: u32,
    start_released: u32,
    entry_executed: u32,
    finished: u32,
    pub(super) joined: u32,
    stop_requested: u32,
    callback_exception: u32,
    pub(super) exit_code: u32,
    pub(super) host_thread_id: u32,
    join_pending: u32,
    zero: u32,
    worker_id: u64,
    guest_stack_bytes: u64,
    host_stack_reserve_bytes: u64,
    creator_rva: u32,
    entry_rva: u32,
}
/// `fgo_boot_worker_host_stats`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Stats {
    version: u32,
    workers_created: u32,
    workers_started: u32,
    workers_finished: u32,
    workers_joined: u32,
    workers_retained: u32,
    callback_exceptions: u32,
}
/// The two calls that may throw, for C++ to make. Each says whether it did.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Calls {
    entry: unsafe extern "C" fn(entry: *const c_void, user: *mut c_void, worker: *const Worker, code: *mut u32) -> bool,
    observe: unsafe extern "C" fn(observe: *const c_void, user: *mut c_void, event: *const Event) -> bool,
}

#[derive(Default)]
struct State {
    /// The system's thread, until it is joined.
    thread: Option<system::Thread>,
    thread_id: u32,
    exit_code: u32,
    ready: bool,
    released: bool,
    entered: bool,
    finished: bool,
    joined: bool,
    exception: bool,
    joining: bool,
    /// Where the system has no such thing: what was asked for last.
    ideal_processor: Option<u32>,
}
/// `fgo_boot_worker`: there until its host goes.
pub struct Worker {
    description: Description,
    calls: Calls,
    id: u64,
    stop: AtomicBool,
    changed: Condvar,
    state: Mutex<State>,
}
struct List {
    workers: Vec<*mut Worker>,
    /// No new one, and none is started.
    closed: bool,
}
/// `fgo_boot_worker_host`
pub struct Host {
    owner: u32,
    calls: Calls,
    list: Mutex<List>,
}
thread_local!(static ACTIVE: Cell<*const Worker> = const { Cell::new(ptr::null()) });

impl Worker {
    fn state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }
    fn stopped(&self) -> bool {
        self.stop.load(Ordering::Acquire)
    }
    fn snapshot(&self, s: &State) -> Snapshot {
        let d = &self.description;
        Snapshot {
            version: 1,
            host_ready: s.ready.into(),
            start_released: s.released.into(),
            entry_executed: s.entered.into(),
            finished: s.finished.into(),
            joined: s.joined.into(),
            stop_requested: self.stopped().into(),
            callback_exception: s.exception.into(),
            exit_code: s.exit_code,
            host_thread_id: s.thread_id,
            join_pending: s.joining.into(),
            zero: 0,
            worker_id: self.id,
            guest_stack_bytes: d.guest_stack_bytes,
            host_stack_reserve_bytes: d.host_stack_reserve_bytes,
            creator_rva: d.creator_rva,
            entry_rva: d.entry_rva,
        }
    }
    /// Something of ours threw: the thread is asked to stop.
    fn threw(&self) {
        let mut s = self.state();
        s.exception = true;
        self.stop.store(true, Ordering::Release);
        drop(s);
        self.changed.notify_all();
    }
    /// Tells whoever looks on, with none of our locks taken.
    fn tell(&self, event: u32) {
        let d = &self.description;
        if d.observe.is_null() {
            return;
        }
        let e = {
            let s = self.state();
            Event {
                version: 1,
                event,
                creator_rva: d.creator_rva,
                entry_rva: d.entry_rva,
                host_thread_id: s.thread_id,
                zero: 0,
                worker_id: self.id,
                entry_executed: s.entered.into(),
                exit_code: s.exit_code,
                callback_exception: s.exception.into(),
                zero_2: 0,
            }
        };
        // SAFETY: the C++ side's function, with what its owner gave for it.
        if unsafe { (self.calls.observe)(d.observe, d.observer_user, &e) } {
            self.threw();
        }
    }
    /// The whole life of the thread.
    fn run(&self) -> u32 {
        ACTIVE.set(self);
        {
            let mut s = self.state();
            (s.thread_id, s.ready) = (thread_id(), true);
        }
        self.changed.notify_all();
        self.tell(READY);
        let enter = {
            let shut = |s: &mut State| !s.released && !self.stopped();
            let mut s = self.changed.wait_while(self.state(), shut).unwrap_or_else(PoisonError::into_inner);
            s.entered = !self.stopped();
            s.entered
        };
        let mut code = 0;
        if enter {
            self.tell(ENTERED);
            // SAFETY: as in `tell`.
            if unsafe { (self.calls.entry)(self.description.entry, self.description.entry_user, self, &mut code) } {
                self.threw();
            }
        }
        {
            let mut s = self.state();
            (s.exit_code, s.finished) = (code, true);
        }
        self.changed.notify_all();
        self.tell(EXITED);
        code
    }
    fn wait_ready(&self, time: Duration) -> Status {
        let (s, _) = self.changed.wait_timeout_while(self.state(), time, |s| !s.ready).unwrap_or_else(PoisonError::into_inner);
        match (s.ready, s.exception) {
            (false, _) => Status::Unavailable,
            (_, true) => Status::DriverError,
            _ => Status::Ok,
        }
    }
    fn request_stop(&self) {
        if !self.stop.swap(true, Ordering::AcqRel) {
            self.tell(STOP_REQUESTED);
        }
        /* one that looked before and does not wait yet has the lock */
        drop(self.state());
        self.changed.notify_all();
    }
    /// None: it is not for this thread to do.
    fn join(&self, milliseconds: u32) -> Option<(Snapshot, Status)> {
        let mut s = self.state();
        if ptr::eq(ACTIVE.get(), self) {
            return None;
        }
        let now = |s: &State, status| Some((self.snapshot(s), status));
        if s.joining {
            return now(&s, Status::Unavailable);
        }
        let Some(thread) = s.thread.filter(|_| !s.joined) else {
            return now(&s, if s.exception { Status::DriverError } else { Status::Ok });
        };
        s.joining = true;
        drop(s);
        let ended = thread.join(milliseconds);
        let mut s = self.state();
        match ended {
            Ok(code) => (s.thread, s.exit_code) = (None, code),
            Err(status) => {
                s.joining = false;
                return now(&s, status);
            }
        }
        drop(s);
        self.tell(JOINED);
        let mut s = self.state();
        (s.joined, s.joining) = (true, false);
        now(&s, if s.exception { Status::DriverError } else { Status::Ok })
    }
}
impl Host {
    fn list(&self) -> MutexGuard<'_, List> {
        self.list.lock().unwrap_or_else(PoisonError::into_inner)
    }
    /// One of ours, or nothing: the pointer is not looked into before.
    fn worker(&self, w: *const Worker) -> Option<&Worker> {
        // SAFETY: in the list, so it is there as long as the host.
        self.list().workers.iter().find(|x| ptr::eq(**x, w)).map(|w| unsafe { &**w })
    }
    fn create(&self, d: &Description) -> Result<*mut Worker, Status> {
        let stacks = (1..=64 * MIB).contains(&d.guest_stack_bytes) && (MIB..=256 * MIB).contains(&d.host_stack_reserve_bytes);
        if d.version != 1 || d.entry.is_null() || d.atomic_contract_ready > 1 || !stacks {
            return Err(Status::Invalid);
        }
        let mut list = self.list();
        if d.atomic_contract_ready == 0 || list.closed || list.workers.len() == CAPACITY {
            return Err(Status::Unavailable);
        }
        let worker = Box::into_raw(Box::new(Worker {
            description: *d,
            calls: self.calls,
            id: list.workers.len() as u64 + 1,
            stop: AtomicBool::new(false),
            changed: Condvar::new(),
            state: Mutex::default(),
        }));
        // SAFETY: just made. The thread has only a shared reference, and the worker goes after it was joined.
        unsafe {
            let mut state = (*worker).state();
            match system::Thread::start(worker, d.host_stack_reserve_bytes) {
                Some(thread) => state.thread = Some(thread),
                None => {
                    drop(state);
                    drop(Box::from_raw(worker));
                    return Err(Status::DriverError);
                }
            }
        }
        list.workers.push(worker);
        Ok(worker)
    }
    fn start(&self, w: *const Worker) -> Status {
        let Some(worker) = self.worker(w) else { return Status::Invalid };
        {
            let list = self.list();
            if list.closed {
                return Status::Unavailable;
            }
            let mut s = worker.state();
            if !s.ready || s.released || s.finished || worker.stopped() {
                return Status::Invalid;
            }
            s.released = true;
        }
        worker.changed.notify_all();
        Status::Ok
    }
    fn stop_all(&self) {
        let workers = {
            let mut list = self.list();
            list.closed = true;
            list.workers.clone()
        };
        // SAFETY: of the list, as in `worker`.
        workers.into_iter().for_each(|w| unsafe { (*w).request_stop() });
    }
    fn stats(&self) -> Stats {
        let list = self.list();
        let mut all = Stats { version: 1, workers_created: list.workers.len() as u32, ..Stats::default() };
        for w in &list.workers {
            // SAFETY: of the list, as in `worker`.
            let s = unsafe { (**w).state() };
            all.workers_started += u32::from(s.entered);
            all.workers_finished += u32::from(s.finished);
            all.workers_joined += u32::from(s.joined);
            all.workers_retained += u32::from(!s.joined || s.joining);
            all.callback_exceptions += u32::from(s.exception);
        }
        all
    }
    /// All of them in that time, also those that begin meanwhile.
    fn join_all(&self, milliseconds: u32) -> Status {
        let (begun, time) = (Instant::now(), Duration::from_millis(milliseconds.into()));
        let mut total = Status::Ok;
        for i in 0.. {
            let Some(w) = self.list().workers.get(i).copied() else { break };
            let left = time.saturating_sub(begun.elapsed()).as_millis() as u32;
            // SAFETY: of the list, as in `worker`.
            let (joined, status) = unsafe { (*w).join(left) }.map_or((false, Status::Invalid), |(s, status)| (s.joined != 0, status));
            match status {
                Status::Ok if !joined => return Status::Unavailable,
                status if !joined => return status,
                Status::Ok => {}
                status => total = status,
            }
        }
        total
    }
}

#[cfg(windows)]
mod system {
    use super::{Status, Worker};
    use std::{ffi::c_void, ptr::null_mut};

    type Handle = *mut c_void;
    unsafe extern "C" {
        fn _beginthreadex(
            security: *mut c_void,
            stack: u32,
            start: unsafe extern "system" fn(*mut c_void) -> u32,
            argument: *mut c_void,
            flags: u32,
            id: *mut u32,
        ) -> Handle;
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn WaitForSingleObject(handle: Handle, milliseconds: u32) -> u32;
        fn GetExitCodeThread(handle: Handle, code: *mut u32) -> i32;
        fn CloseHandle(handle: Handle) -> i32;
        fn SetThreadIdealProcessor(handle: Handle, processor: u32) -> u32;
        fn SetThreadPriority(handle: Handle, priority: i32) -> i32;
        safe fn GetLastError() -> u32;
    }
    const STACK_SIZE_IS_A_RESERVATION: u32 = 0x1_0000;
    const WAIT_TIMEOUT: u32 = 258;
    /// Ours, from `start` to a `join` that went well.
    #[derive(Clone, Copy)]
    pub struct Thread(Handle);
    /// The C library ends its own part after this; `join` waits for that too.
    unsafe extern "system" fn main(worker: *mut c_void) -> u32 {
        // SAFETY: from `start`: it outlives its thread.
        unsafe { (*worker.cast::<Worker>()).run() }
    }
    impl Thread {
        pub fn start(worker: *mut Worker, stack: u64) -> Option<Self> {
            let mut id = 0;
            // SAFETY: `main` gets what it asks for.
            let handle = unsafe { _beginthreadex(null_mut(), stack as u32, main, worker.cast(), STACK_SIZE_IS_A_RESERVATION, &mut id) };
            (!handle.is_null()).then_some(Self(handle))
        }
        /// Its exit code.
        pub fn join(self, milliseconds: u32) -> Result<u32, Status> {
            let mut code = 0;
            // SAFETY: our handle; it is closed once, by the one call that `State::joining` lets through.
            unsafe {
                match WaitForSingleObject(self.0, milliseconds) {
                    0 => {}
                    WAIT_TIMEOUT => return Err(Status::Unavailable),
                    _ => return Err(Status::DriverError),
                }
                if GetExitCodeThread(self.0, &mut code) == 0 || CloseHandle(self.0) == 0 {
                    return Err(Status::IoError);
                }
            }
            Ok(code)
        }
        /// The one before, or all ones; and the system's error.
        pub fn set_ideal_processor(self, processor: u32, _: &mut Option<u32>) -> (u32, u32) {
            // SAFETY: our handle.
            (unsafe { SetThreadIdealProcessor(self.0, processor) }, GetLastError())
        }
        /// Not 0: done; and the system's error.
        pub fn set_priority(self, _: u32, priority: i32) -> (i32, u32) {
            // SAFETY: our handle.
            (unsafe { SetThreadPriority(self.0, priority) }, GetLastError())
        }
    }
}
/// The same promises on Linux, with Windows' numbers for the errors.
#[cfg(not(windows))]
mod system {
    use super::{Status, Worker};
    use std::{
        ffi::{c_int, c_long, c_void},
        fmt::Write,
        io,
        ptr::null_mut,
        sync::atomic::{AtomicU32, Ordering::Relaxed},
    };

    /// `pthread_attr_t` of glibc: 56 bytes, or 64
    #[repr(C, align(8))]
    struct Attributes([u8; 64]);
    #[repr(C)]
    #[derive(Default)]
    struct Time {
        seconds: i64,
        nanoseconds: c_long,
    }
    unsafe extern "C" {
        fn pthread_attr_init(a: *mut Attributes) -> c_int;
        fn pthread_attr_setstacksize(a: *mut Attributes, bytes: usize) -> c_int;
        fn pthread_attr_destroy(a: *mut Attributes) -> c_int;
        fn pthread_create(thread: *mut usize, a: *const Attributes, start: unsafe extern "C" fn(*mut c_void) -> *mut c_void, argument: *mut c_void) -> c_int;
        #[cfg_attr(fgo_ps5, link_name = "fgo_ps5_timedjoin")]
        fn pthread_timedjoin_np(thread: usize, result: *mut *mut c_void, until: *const Time) -> c_int;
        fn clock_gettime(clock: c_int, out: *mut Time) -> c_int;
        fn sysconf(name: c_int) -> c_long;
        safe fn getpriority(which: c_int, who: u32) -> c_int;
        safe fn setpriority(which: c_int, who: u32, nice: c_int) -> c_int;
        #[cfg_attr(fgo_ps5, link_name = "__error")]
        fn __errno_location() -> *mut c_int;
        #[cfg(feature = "sdl3")]
        safe fn SDL_SetLinuxThreadPriority(thread: i64, nice: c_int) -> bool;
    }
    const CLOCK_REALTIME: c_int = 0;
    const PROCESSORS: c_int = if cfg!(fgo_ps5) { 57 } else { 83 };
    const PRIO_PROCESS: c_int = 0;
    const EPERM: i32 = 1;
    const ESRCH: i32 = 3;
    const EACCES: i32 = 13;
    const ETIMEDOUT: c_int = if cfg!(fgo_ps5) { 60 } else { 110 };
    const INVALID_PARAMETER: u32 = 87;
    /// Windows' `MAXIMUM_PROCESSORS`: asks without changing, and what a thread has first.
    const NO_PROCESSOR: u32 = 64;

    #[derive(Clone, Copy)]
    pub struct Thread(usize);
    unsafe extern "C" fn main(worker: *mut c_void) -> *mut c_void {
        /* a new thread has its maker's floating-point settings here and the usual ones on Windows */
        let usual = 0x1f80_u32;
        // SAFETY: the usual settings. The worker is from `start` and outlives its thread.
        unsafe {
            std::arch::asm!("ldmxcsr [{}]", in(reg) &usual, options(nostack, readonly));
            (*worker.cast::<Worker>()).run() as usize as *mut c_void
        }
    }
    fn error() -> i32 {
        io::Error::last_os_error().raw_os_error().unwrap_or(0)
    }
    /// The thread's nice value.
    fn nice_of(thread: u32) -> Result<i32, i32> {
        // SAFETY: this thread's own variable. -1 is a value like any other, so only this tells an error.
        unsafe { *__errno_location() = 0 }
        let nice = getpriority(PRIO_PROCESS, thread);
        match error() {
            0 => Ok(nice),
            e => Err(e),
        }
    }
    fn set_nice(thread: u32, nice: i32) -> Result<(), i32> {
        if setpriority(PRIO_PROCESS, thread, nice) == 0 { Ok(()) } else { Err(error()) }
    }
    #[cfg(feature = "sdl3")]
    fn ask_the_desktop(thread: u32, nice: i32) -> Option<bool> {
        Some(SDL_SetLinuxThreadPriority(thread.into(), nice))
    }
    #[cfg(not(feature = "sdl3"))]
    fn ask_the_desktop(_: u32, _: i32) -> Option<bool> {
        None
    }
    /// One line for each of the first 16.
    struct Report {
        priority: i32,
        nice: i32,
        refused: i32,
        backend: &'static str,
    }
    impl Report {
        fn write(&self, applied: Result<i32, i32>, native_error: u32, restored: Option<(i32, bool)>) {
            static LINES: AtomicU32 = AtomicU32::new(0);
            if LINES.fetch_add(1, Relaxed) >= 16 {
                return;
            }
            let Self { priority, nice, refused, backend } = self;
            let mut line = format!("portable.scheduler operation=set-priority requested={priority} requested_nice={nice}");
            if let Ok(applied) = applied {
                _ = write!(line, " applied_nice={applied}");
            }
            let result = u32::from(native_error == 0);
            _ = write!(line, " result={result} native_error={native_error} posix_error={refused} backend={backend}");
            if let Some((error, restored)) = restored {
                _ = write!(line, " restore_error={error} restored={}", u32::from(restored));
            }
            eprintln!("{line}");
        }
    }
    impl Thread {
        pub fn start(worker: *mut Worker, stack: u64) -> Option<Self> {
            let (mut a, mut thread) = (Attributes([0; 64]), 0);
            // SAFETY: `main` gets what it asks for; the attributes are ours, begun and ended here.
            let started = unsafe {
                if pthread_attr_init(&mut a) != 0 {
                    return None;
                }
                let started = pthread_attr_setstacksize(&mut a, stack as usize) == 0 && pthread_create(&mut thread, &a, main, worker.cast()) == 0;
                pthread_attr_destroy(&mut a);
                started
            };
            started.then_some(Self(thread))
        }
        /// Its exit code.
        pub fn join(self, milliseconds: u32) -> Result<u32, Status> {
            let (mut until, mut result) = (Time::default(), null_mut());
            // SAFETY: room for the answers; our thread, joined once by the one call that `State::joining` lets through.
            let joined = unsafe {
                clock_gettime(CLOCK_REALTIME, &mut until);
                let nanoseconds = until.nanoseconds + c_long::from(milliseconds % 1000) * 1_000_000;
                until.seconds += i64::from(milliseconds / 1000) + nanoseconds / 1_000_000_000;
                until.nanoseconds = nanoseconds % 1_000_000_000;
                pthread_timedjoin_np(self.0, &mut result, &until)
            };
            match joined {
                0 => Ok(result.addr() as u32),
                ETIMEDOUT => Err(Status::Unavailable),
                _ => Err(Status::DriverError),
            }
        }
        /// There is only a wish on Windows and no such thing here, where one can only forbid the others: it is remembered.
        pub fn set_ideal_processor(self, processor: u32, last: &mut Option<u32>) -> (u32, u32) {
            let previous = last.unwrap_or(NO_PROCESSOR);
            if processor == NO_PROCESSOR {
                return (previous, 0);
            }
            // SAFETY: a number for a number.
            let there = unsafe { sysconf(PROCESSORS) };
            if processor > NO_PROCESSOR || c_long::from(processor) >= there {
                return (u32::MAX, INVALID_PARAMETER);
            }
            *last = Some(processor);
            (previous, 0)
        }
        /// Windows' priority as a nice value. Refused, the desktop is asked, which knows a way for games; what the kernel says
        /// afterwards is what counts. 1: done; and Windows' number for the error.
        pub fn set_priority(self, thread: u32, priority: i32) -> (i32, u32) {
            let nice = match priority {
                -2..=2 => -5 * priority,
                -15 => 19,
                15 => -20,
                _ => return (0, INVALID_PARAMETER),
            };
            if thread == 0 {
                return (0, INVALID_PARAMETER);
            }
            /* the console has no nice values: accepted and left as it is */
            if cfg!(fgo_ps5) {
                return (1, 0);
            }
            let before = nice_of(thread);
            let first = set_nice(thread, nice);
            let refused = first.err().unwrap_or(0);
            let desktop = if [EACCES, EPERM].contains(&refused) { ask_the_desktop(thread, nice) } else { None };
            let accepted = desktop.unwrap_or(first.is_ok());
            let applied = nice_of(thread);
            let report = Report { priority, nice, refused, backend: if desktop.is_some() { "sdl" } else { "posix" } };
            if accepted && applied.is_ok_and(|n| n <= nice) {
                report.write(applied, 0, None);
                return (1, 0);
            }
            let native_error = match if accepted { applied.err().unwrap_or(EACCES) } else { refused } {
                ESRCH => super::INVALID_HANDLE,
                EACCES | EPERM => 5,
                _ => INVALID_PARAMETER,
            };
            /* less than what was asked for is not what was asked for: as before, if it can be */
            let Some(before) = before.ok().filter(|_| accepted || desktop.is_some()) else {
                report.write(applied, native_error, None);
                return (0, native_error);
            };
            let restored = set_nice(thread, before);
            let now = nice_of(thread);
            let error = restored.err().or(now.err()).unwrap_or(0);
            report.write(now, native_error, Some((error, restored.is_ok() && now == Ok(before))));
            (0, native_error)
        }
    }
}

pub(super) mod ffi {
    use super::*;

    /// `fgo_boot_worker_host_create`, for the C++ side, with what it catches for us.
    ///
    /// # Safety
    /// Every function here: pointers are null or valid for what they are. A host is null or from here and not yet destroyed; a
    /// worker may be anything where its host is given too, and what it was made with is there until it was joined.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_host_create_with(calls: *const Calls, out: *mut *mut Host) -> Status {
        // SAFETY: the caller's promise.
        let (Some(calls), false) = (unsafe { calls.as_ref() }, out.is_null()) else { return Status::Invalid };
        let list = Mutex::new(List { workers: Vec::new(), closed: false });
        // SAFETY: the caller's promise.
        unsafe { out.write(Box::into_raw(Box::new(Host { owner: thread_id(), calls: *calls, list }))) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    unsafe fn member<'a>(h: *const Host, w: *const Worker) -> Option<&'a Worker> {
        // SAFETY: the caller's.
        unsafe { h.as_ref() }?.worker(w)
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_create(h: *const Host, d: *const Description, out: *mut *mut Worker) -> Status {
        // SAFETY: the caller's promise.
        let (Some(h), Some(d), false) = (unsafe { h.as_ref() }, unsafe { d.as_ref() }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        h.create(d).map(|w| unsafe { out.write(w) }).into()
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_wait_ready(h: *const Host, w: *const Worker, milliseconds: u32) -> Status {
        // SAFETY: the caller's promise.
        let worker = unsafe { member(h, w) }.filter(|_| milliseconds <= LONGEST);
        worker.map_or(Status::Invalid, |w| w.wait_ready(Duration::from_millis(milliseconds.into())))
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_start(h: *const Host, w: *const Worker) -> Status {
        // SAFETY: the caller's promise.
        unsafe { h.as_ref() }.map_or(Status::Invalid, |h| h.start(w))
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_request_stop(h: *const Host, w: *const Worker) -> Status {
        // SAFETY: the caller's promise.
        unsafe { member(h, w) }.map(Worker::request_stop).ok_or(Status::Invalid).into()
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_host_request_stop(h: *const Host) -> Status {
        // SAFETY: the caller's promise.
        unsafe { h.as_ref() }.map(Host::stop_all).ok_or(Status::Invalid).into()
    }
    /// # Safety
    /// Null or a worker whose host is there.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_stop_requested(w: *const Worker) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref() }.is_some_and(Worker::stopped).into()
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_snapshot_read(h: *const Host, w: *const Worker, out: *mut Snapshot) -> Status {
        // SAFETY: the caller's promise.
        let (Some(w), false) = (unsafe { member(h, w) }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        unsafe { out.write(w.snapshot(&w.state())) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_host_snapshot(h: *const Host, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        let (Some(h), false) = (unsafe { h.as_ref() }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        unsafe { out.write(h.stats()) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_set_ideal_processor(
        h: *const Host,
        w: *const Worker,
        processor: u32,
        previous: *mut u32,
        error: *mut u32,
    ) -> Status {
        // SAFETY: the caller's promise.
        let (Some(w), false, false) = (unsafe { member(h, w) }, previous.is_null(), error.is_null()) else { return Status::Invalid };
        let mut s = w.state();
        let thread = s.thread.filter(|_| cfg!(windows) || !s.finished);
        let answer = thread.map_or((u32::MAX, INVALID_HANDLE), |t| t.set_ideal_processor(processor, &mut s.ideal_processor));
        // SAFETY: the caller's promise.
        unsafe {
            previous.write(answer.0);
            error.write(answer.1);
        }
        if answer.0 == u32::MAX { Status::DriverError } else { Status::Ok }
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_set_priority(h: *const Host, w: *const Worker, priority: i32, result: *mut i32, error: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        let (Some(w), false, false) = (unsafe { member(h, w) }, result.is_null(), error.is_null()) else { return Status::Invalid };
        let s = w.state();
        /* elsewhere it goes by the thread's number, which another may have once it is over */
        let answer = s.thread.filter(|_| cfg!(windows) || !s.finished).map_or((0, INVALID_HANDLE), |t| t.set_priority(s.thread_id, priority));
        // SAFETY: the caller's promise.
        unsafe {
            result.write(answer.0);
            error.write(answer.1);
        }
        if answer.0 == 0 { Status::DriverError } else { Status::Ok }
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_join(h: *const Host, w: *const Worker, milliseconds: u32, out: *mut Snapshot) -> Status {
        // SAFETY: the caller's promise.
        let worker = unsafe { member(h, w) }.filter(|_| milliseconds <= LONGEST && !out.is_null());
        let Some((snapshot, status)) = worker.and_then(|w| w.join(milliseconds)) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        unsafe { out.write(snapshot) }
        status
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    unsafe fn owned<'a>(h: *const Host) -> Option<&'a Host> {
        // SAFETY: the caller's.
        unsafe { h.as_ref() }.filter(|h| h.owner == thread_id())
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_host_join_all(h: *const Host, milliseconds: u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { owned(h) }.filter(|_| milliseconds <= LONGEST).map_or(Status::Invalid, |h| h.join_all(milliseconds))
    }
    /// # Safety
    /// See `fgo_boot_worker_host_create_with`; no other call is in it.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_worker_host_destroy(h: *mut Host) -> Status {
        // SAFETY: the caller's promise; each worker was joined, so nothing uses it.
        unsafe {
            let Some(host) = owned(h) else { return Status::Invalid };
            let workers = {
                let mut list = host.list();
                let over = |w: &*mut Worker| {
                    let s = (**w).state();
                    s.joined && !s.joining
                };
                if !list.workers.iter().all(over) {
                    return Status::Unavailable;
                }
                std::mem::take(&mut list.workers)
            };
            workers.into_iter().for_each(|w| drop(Box::from_raw(w)));
            drop(Box::from_raw(h));
        }
        Status::Ok
    }
}
