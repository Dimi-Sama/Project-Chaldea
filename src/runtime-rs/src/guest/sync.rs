//! The locks of the game's C++ library and the kernel's events, on any system (contract: `src/guest/boot/executor/guest_sync.h`,
//! whose C++ names lead here through `guest_sync_rust.cpp`).
//!
//! A mutex and a condition variable live where the game put them, with the numbers that the game's code could read at the
//! places where Microsoft's library has them. Our own lock is behind a pointer in the part that only that library used. The
//! rules are those of MSVC 14.44 (`mutex.cpp`, `cond.cpp`): a plain mutex counts its owner's locks, one that is neither plain
//! nor recursive refuses a second one, and a wait gives up one level and takes it back.
use super::thread_id;
use std::{
    cell::UnsafeCell,
    mem::{offset_of, transmute},
    ptr,
    sync::{
        Arc, Condvar, Mutex, MutexGuard, PoisonError, TryLockError,
        atomic::{AtomicI32, AtomicU32, Ordering::Relaxed},
    },
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

/* _Thrd_result */
pub const SUCCESS: i32 = 0;
pub const NO_MEMORY: i32 = 1;
pub const TIMED_OUT: i32 = 2;
pub const BUSY: i32 = 3;
pub const ERROR: i32 = 4;
/* _Mtx_ kinds */
pub const PLAIN: i32 = 1;
pub const TRY: i32 = 2;
pub const TIMED: i32 = 4;
pub const RECURSIVE: i32 = 0x100;
const NOBODY: i32 = -1;

/// `_timespec64`: since 1970.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Time {
    seconds: i64,
    nanoseconds: i32,
    zero: i32,
}
impl Time {
    const ZERO: Self = Self { seconds: 0, nanoseconds: 0, zero: 0 };
    fn now() -> Self {
        let t = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default();
        Self { seconds: t.as_secs() as i64, nanoseconds: t.subsec_nanos() as i32, zero: 0 }
    }
    /// The milliseconds until then, rounded up; 0 once it has passed.
    fn left(&self) -> u32 {
        let now = Self::now();
        let more = (i64::from(self.nanoseconds) - i64::from(now.nanoseconds) + 999_999) / 1_000_000;
        self.seconds.wrapping_sub(now.seconds).wrapping_mul(1000).wrapping_add(more).clamp(0, 0x7fff_ffff) as u32
    }
    fn passed(&self) -> bool {
        let now = Self::now();
        (now.seconds, now.nanoseconds) >= (self.seconds, self.nanoseconds)
    }
}

/// A lock that is taken in one call and released in another.
struct HostMutex {
    /// The owner's. Before `lock`, so that it goes first.
    held: UnsafeCell<Option<MutexGuard<'static, ()>>>,
    lock: Mutex<()>,
}
impl HostMutex {
    /// # Safety
    /// Here and below: the lock stays where it is until it is released. `give_back` and `take` are for the thread that has it.
    unsafe fn keep(&self, guard: MutexGuard<'_, ()>) {
        // SAFETY: the caller's; only the owner touches `held`, and it is the owner now.
        unsafe { *self.held.get() = Some(transmute::<MutexGuard<'_, ()>, MutexGuard<'static, ()>>(guard)) }
    }
    unsafe fn lock(&self) {
        // SAFETY: the caller's.
        unsafe { self.keep(self.lock.lock().unwrap_or_else(PoisonError::into_inner)) }
    }
    unsafe fn try_lock(&self) -> bool {
        let guard = match self.lock.try_lock() {
            Ok(guard) => guard,
            Err(TryLockError::Poisoned(e)) => e.into_inner(),
            Err(TryLockError::WouldBlock) => return false,
        };
        // SAFETY: the caller's.
        unsafe { self.keep(guard) }
        true
    }
    unsafe fn take(&self) -> Option<MutexGuard<'static, ()>> {
        // SAFETY: the caller's.
        unsafe { (*self.held.get()).take() }
    }
}
/// A lock of ours that a thread may take again while it has it, and that is taken in one call and released in another.
pub(super) struct Recursive(GuestMutex);
impl Recursive {
    pub fn new() -> Self {
        Self(GuestMutex::new(PLAIN | RECURSIVE))
    }
    /// # Safety
    /// It stays where it is until `unlock`, by the same thread.
    pub unsafe fn lock(&self) {
        // SAFETY: the caller's.
        unsafe { self.0.acquire(None) };
    }
    /// # Safety
    /// See `lock`.
    pub unsafe fn unlock(&self) {
        // SAFETY: the caller's.
        unsafe { self.0.release() }
    }
}
impl Drop for Recursive {
    fn drop(&mut self) {
        // SAFETY: made in `new`, and used for the last time.
        drop(unsafe { Box::from_raw(self.0.host) });
    }
}
// SAFETY: its numbers are atomic, and its pointer leads to a lock.
unsafe impl Send for Recursive {}
// SAFETY: the same.
unsafe impl Sync for Recursive {}
struct HostCondition {
    condvar: Condvar,
    waiting: AtomicU32,
}
/// `_Mtx_internal_imp_t`
#[repr(C)]
pub struct GuestMutex {
    kind: i32,
    zero: i32,
    magic: u64,
    host: *mut HostMutex,
    unused: [u8; 48],
    owner: AtomicI32,
    count: AtomicI32,
}
/// `_Cnd_internal_imp_t`
#[repr(C)]
pub struct GuestCondition {
    magic: u64,
    host: *mut HostCondition,
    unused: [u8; 56],
}
pub const MUTEX_BYTES: usize = 80;
pub const CONDITION_BYTES: usize = 72;
const _: () = assert!(size_of::<GuestMutex>() == MUTEX_BYTES && offset_of!(GuestMutex, owner) == 72 && offset_of!(GuestMutex, count) == 76);
const _: () = assert!(size_of::<GuestCondition>() == CONDITION_BYTES);
const MUTEX: u64 = u64::from_le_bytes(*b"MTXOWNED");
const CONDITION: u64 = u64::from_le_bytes(*b"CNDOWNED");

fn me() -> i32 {
    thread_id() as i32
}
impl GuestMutex {
    fn new(kind: i32) -> Self {
        let host = Box::into_raw(Box::new(HostMutex { held: UnsafeCell::new(None), lock: Mutex::new(()) }));
        Self { kind, zero: 0, magic: MUTEX, host, unused: [0; 48], owner: AtomicI32::new(NOBODY), count: AtomicI32::new(0) }
    }
    fn ours(&self) -> bool {
        self.magic == MUTEX && !self.host.is_null()
    }
    fn mine(&self) -> bool {
        self.owner.load(Relaxed) == me()
    }
    /// The count after it.
    fn add(&self, n: i32) -> i32 {
        self.count.fetch_add(n, Relaxed).wrapping_add(n)
    }
    /// Without a time, for as long as it takes. `BUSY`: it did not get it.
    ///
    /// # Safety
    /// Here and below: this was initialised and is not destroyed before the end of the call; so is a condition.
    unsafe fn acquire(&self, until: Option<&Time>) -> i32 {
        // SAFETY: the caller's.
        let (host, mine) = (unsafe { &*self.host }, self.mine());
        let plain = self.kind & !RECURSIVE == PLAIN;
        // SAFETY: the caller's.
        let got = mine
            || unsafe {
                match until {
                    Some(t) if !plain => {
                        let once = t.seconds <= 0; /* long ago: no need for the clock */
                        loop {
                            if host.try_lock() {
                                break true;
                            }
                            if once || t.left() == 0 {
                                break false;
                            }
                            thread::yield_now();
                        }
                    }
                    _ => {
                        host.lock();
                        true
                    }
                }
            };
        if got {
            if !mine {
                self.owner.store(me(), Relaxed);
            }
            if self.add(1) == 1 || plain || self.kind & RECURSIVE != 0 {
                return SUCCESS;
            }
            self.add(-1);
        }
        BUSY
    }
    /// # Safety
    /// See `acquire`; the calling thread has it.
    unsafe fn release(&self) {
        if self.add(-1) == 0 {
            // SAFETY: the caller's.
            unsafe { self.free() }
        }
    }
    /// # Safety
    /// See `release`.
    unsafe fn free(&self) {
        self.owner.store(NOBODY, Relaxed);
        // SAFETY: the caller's.
        drop(unsafe { (*self.host).take() });
    }
    /// The levels that it gave back.
    ///
    /// # Safety
    /// See `acquire`.
    unsafe fn release_all(&self) -> u32 {
        let count = if self.ours() && self.mine() { self.count.load(Relaxed) } else { 0 };
        if count <= 0 {
            return 0;
        }
        self.count.store(0, Relaxed);
        // SAFETY: the caller's, and it has it.
        unsafe { self.free() }
        count as u32
    }
}
impl GuestCondition {
    fn ours(&self) -> bool {
        self.magic == CONDITION && !self.host.is_null()
    }
    /// Whether it was woken before the time was over.
    ///
    /// # Safety
    /// See `GuestMutex::acquire`; the calling thread has the mutex, once.
    unsafe fn wait(&self, mutex: &GuestMutex, time: Option<Duration>) -> bool {
        // SAFETY: the caller's.
        let (host, lock) = unsafe { (&*self.host, &*mutex.host) };
        mutex.owner.store(NOBODY, Relaxed);
        mutex.add(-1);
        host.waiting.fetch_add(1, Relaxed);
        // SAFETY: the caller's.
        let guard = unsafe { lock.take() }.unwrap_or_else(|| lock.lock.lock().unwrap_or_else(PoisonError::into_inner));
        let (guard, woken) = match time {
            None => (host.condvar.wait(guard).unwrap_or_else(PoisonError::into_inner), true),
            Some(time) => {
                let (guard, end) = host.condvar.wait_timeout(guard, time).unwrap_or_else(PoisonError::into_inner);
                (guard, !end.timed_out())
            }
        };
        // SAFETY: the caller's.
        unsafe { lock.keep(guard) }
        host.waiting.fetch_sub(1, Relaxed);
        mutex.owner.store(me(), Relaxed);
        mutex.add(1);
        woken
    }
}

/* ---- the kernel's events */
const WAIT_TIMEOUT: u32 = 258;
const FAILED: u32 = u32::MAX;
const INFINITE: u32 = u32::MAX;
const MOST_EVENTS: usize = 64;
/// An event's number is this and four times its place.
const FIRST_EVENT: u64 = 0x3e00_0000;
struct Event {
    manual: bool,
    set: bool,
    /// Of each call that waits for it, what wakes that one only.
    waiting: Vec<Arc<Condvar>>,
}
impl Event {
    fn wake(&self) {
        self.waiting.iter().for_each(|w| w.notify_one());
    }
}
struct Events(Vec<Option<Event>>);
static EVENTS: Mutex<Events> = Mutex::new(Events(Vec::new()));
fn events() -> MutexGuard<'static, Events> {
    EVENTS.lock().unwrap_or_else(PoisonError::into_inner)
}
impl Events {
    fn place(handle: u64) -> Option<usize> {
        let at = handle.checked_sub(FIRST_EVENT).filter(|at| at & 3 == 0)?;
        usize::try_from(at >> 2).ok()
    }
    fn get(&mut self, handle: u64) -> Option<&mut Event> {
        self.0.get_mut(Self::place(handle)?)?.as_mut()
    }
    fn create(&mut self, manual: bool, set: bool) -> u64 {
        let at = self.0.iter().position(Option::is_none).unwrap_or(self.0.len());
        if at == self.0.len() {
            self.0.push(None);
        }
        self.0[at] = Some(Event { manual, set, waiting: Vec::new() });
        FIRST_EVENT + 4 * at as u64
    }
    /// The first of them that is set, and whether all are. None: one of them is not there.
    fn look(&mut self, handles: &[u64]) -> Option<(Option<usize>, bool)> {
        let (mut first, mut all) = (None, true);
        for (i, handle) in handles.iter().enumerate() {
            match self.get(*handle)?.set {
                true => first = first.or(Some(i)),
                false => all = false,
            }
        }
        Some((first, all))
    }
    /// One that is not manual is over with the wait that it ended.
    fn used(&mut self, handle: u64) {
        if let Some(event) = self.get(handle).filter(|e| !e.manual) {
            event.set = false;
        }
    }
}
fn wait(handles: &[u64], all: bool, milliseconds: u32) -> u32 {
    thread_local!(static WAKE: Arc<Condvar> = Arc::default());
    let begun = Instant::now();
    let time = Duration::from_millis(milliseconds.into());
    let mut events = events();
    let mut over = milliseconds == 0;
    loop {
        match events.look(handles) {
            None => return FAILED,
            Some((_, true)) if all => {
                handles.iter().for_each(|h| events.used(*h));
                return 0;
            }
            Some((Some(first), _)) if !all => {
                events.used(handles[first]);
                return first as u32;
            }
            _ if over => return WAIT_TIMEOUT,
            _ => {}
        }
        /* on each of them for this one wait. They may be closed or moved meanwhile: they are found again after it */
        let wake = WAKE.with(Arc::clone);
        for handle in handles {
            if let Some(event) = events.get(*handle) {
                event.waiting.push(Arc::clone(&wake));
            }
        }
        if milliseconds == INFINITE {
            events = wake.wait(events).unwrap_or_else(PoisonError::into_inner);
        } else {
            let left = time.saturating_sub(begun.elapsed());
            let (guard, end) = wake.wait_timeout(events, left).unwrap_or_else(PoisonError::into_inner);
            (events, over) = (guard, end.timed_out()); /* then one last look */
        }
        for handle in handles {
            if let Some(event) = events.get(*handle) {
                event.waiting.retain(|w| !Arc::ptr_eq(w, &wake));
            }
        }
    }
}

/// `gsync::EventInfo`
#[repr(C)]
pub struct EventInfo {
    handle: u64,
    manual: bool,
    set: bool,
    waiting: u32,
}

mod ffi {
    use super::*;

    /// # Safety
    /// Every function here: a mutex or a condition is `MUTEX_BYTES` or `CONDITION_BYTES` of memory at a multiple of 8, there
    /// until the call is over, and initialised here before anything else is asked of it. A mutex is released by its owner, and
    /// is the caller's, once, when it waits. Destroyed: nobody uses it.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_init(m: *mut GuestMutex, kind: i32) {
        // SAFETY: the caller's promise.
        unsafe { m.write(GuestMutex::new(kind)) }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_destroy(m: *mut GuestMutex) {
        // SAFETY: the caller's promise; the pointer is ours, and it is used for the last time.
        unsafe {
            if (*m).magic == MUTEX {
                if (*m).ours() {
                    drop(Box::from_raw((*m).host));
                }
                (*m).host = ptr::null_mut();
                (*m).magic = 0;
            }
        }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`; also null, or memory that is something else.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_is_owned(m: *const GuestMutex) -> bool {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref() }.is_some_and(GuestMutex::ours)
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_lock(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*m).acquire(None) }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_trylock(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*m).acquire(Some(&Time::ZERO)) }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`; null: no end.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_timedlock(m: *const GuestMutex, until: *const Time) -> i32 {
        // SAFETY: the caller's promise.
        match unsafe { (*m).acquire(until.as_ref()) } {
            BUSY => TIMED_OUT,
            r => r,
        }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_unlock(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*m).release() }
        SUCCESS
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_current_owns(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { ((*m).mine() && (*m).count.load(Relaxed) != 0).into() }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_release_all(m: *const GuestMutex) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref().map_or(0, |m| m.release_all()) }
    }
    /// The number of its owner, or -1.
    ///
    /// # Safety
    /// See `fgo_guest_mutex_is_owned`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_owner(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref() }.filter(|m| m.ours()).map_or(NOBODY, |m| m.owner.load(Relaxed))
    }
    /// # Safety
    /// See `fgo_guest_mutex_is_owned`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_mutex_count(m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref() }.filter(|m| m.ours()).map_or(0, |m| m.count.load(Relaxed))
    }

    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_init(c: *mut GuestCondition) {
        let host = Box::into_raw(Box::new(HostCondition { condvar: Condvar::new(), waiting: AtomicU32::new(0) }));
        // SAFETY: the caller's promise.
        unsafe { c.write(GuestCondition { magic: CONDITION, host, unused: [0; 56] }) }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_destroy(c: *mut GuestCondition) {
        // SAFETY: as `fgo_guest_mutex_destroy`.
        unsafe {
            if (*c).magic == CONDITION {
                if (*c).ours() {
                    drop(Box::from_raw((*c).host));
                }
                (*c).host = ptr::null_mut();
                (*c).magic = 0;
            }
        }
    }
    /// # Safety
    /// See `fgo_guest_mutex_is_owned`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_is_owned(c: *const GuestCondition) -> bool {
        // SAFETY: the caller's promise.
        unsafe { c.as_ref() }.is_some_and(GuestCondition::ours)
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_wait(c: *const GuestCondition, m: *const GuestMutex) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*c).wait(&*m, None) };
        SUCCESS
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`; null: no end.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_timedwait(c: *const GuestCondition, m: *const GuestMutex, until: *const Time) -> i32 {
        // SAFETY: the caller's promise.
        unsafe {
            let until = until.as_ref();
            let woken = (*c).wait(&*m, until.map(|t| Duration::from_millis(t.left().into())));
            if !woken && until.is_some_and(|t| t.left() == 0) { TIMED_OUT } else { SUCCESS }
        }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_wait_for(c: *const GuestCondition, m: *const GuestMutex, milliseconds: u32) -> i32 {
        // SAFETY: the caller's promise.
        let woken = unsafe { (*c).wait(&*m, Some(Duration::from_millis(milliseconds.into()))) };
        if woken { SUCCESS } else { TIMED_OUT }
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_signal(c: *const GuestCondition) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*(*c).host).condvar.notify_one() }
        SUCCESS
    }
    /// # Safety
    /// See `fgo_guest_mutex_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_broadcast(c: *const GuestCondition) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { (*(*c).host).condvar.notify_all() }
        SUCCESS
    }
    /// The threads that wait on it.
    ///
    /// # Safety
    /// See `fgo_guest_mutex_is_owned`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_condition_waiters(c: *const GuestCondition) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { c.as_ref().filter(|c| c.ours()).map_or(0, |c| (*c.host).waiting.load(Relaxed)) }
    }

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_thread_id() -> u32 {
        thread_id()
    }
    /// # Safety
    /// Room for one.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_time_now(out: *mut Time) {
        // SAFETY: the caller's promise.
        unsafe { out.write(Time::now()) }
    }
    /// In 100 ns since 1970.
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_time_ticks() -> i64 {
        let t = Time::now();
        t.seconds * 10_000_000 + i64::from(t.nanoseconds) / 100
    }
    /// # Safety
    /// A time.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_time_sleep(until: *const Time) {
        // SAFETY: the caller's promise.
        let until = unsafe { *until };
        loop {
            thread::sleep(Duration::from_millis(until.left().into()));
            if until.passed() {
                return;
            }
        }
    }

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_event_create(manual: bool, set: bool) -> u64 {
        events().create(manual, set)
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_event_exists(handle: u64) -> bool {
        events().get(handle).is_some()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_event_set(handle: u64) -> bool {
        events().get(handle).map(|e| (e.set = true, e.wake())).is_some()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_event_reset(handle: u64) -> bool {
        events().get(handle).map(|e| e.set = false).is_some()
    }
    /// Whoever waits for it is told that it is gone.
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_guest_event_close(handle: u64) -> bool {
        let mut events = events();
        let closed = Events::place(handle).and_then(|at| events.0.get_mut(at)?.take());
        closed.map(|e| e.wake()).is_some()
    }
    /// # Safety
    /// Null, or `count` events.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_event_wait(count: u32, handles: *const u64, all: bool, milliseconds: u32) -> u32 {
        if handles.is_null() || count == 0 || count as usize > MOST_EVENTS {
            return FAILED;
        }
        // SAFETY: the caller's promise.
        wait(unsafe { std::slice::from_raw_parts(handles, count as usize) }, all, milliseconds)
    }
    /// How many there are; `out` gets as many of them as it has room for.
    ///
    /// # Safety
    /// Room for `room` of them.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_events_snapshot(out: *mut EventInfo, room: usize) -> usize {
        let events = events();
        let there = events.0.iter().enumerate().filter_map(|(at, e)| Some((at, e.as_ref()?)));
        let mut n = 0;
        for (at, e) in there {
            if n < room {
                let info = EventInfo { handle: FIRST_EVENT + 4 * at as u64, manual: e.manual, set: e.set, waiting: e.waiting.len() as u32 };
                // SAFETY: the caller's promise.
                unsafe { out.add(n).write(info) }
            }
            n += 1;
        }
        n
    }
}
pub(super) use ffi::*;
