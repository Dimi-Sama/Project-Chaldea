//! The mutexes and conditions that the game asks its C++ library for by pointer (contract:
//! `src/guest/boot/thread_primitives.h`): which there are, who has them, and that all are gone at the end.
//!
//! They come from the system's `msvcp140` (Windows) or from `sync`. The pointers are never looked into here: one that is not
//! in the list is refused.
use super::{sync, thread_id};
use crate::{Status, blob::Result};
use std::{
    ffi::c_void,
    ptr::null_mut,
    sync::{
        Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, Ordering::Relaxed},
    },
};

const CAPACITY: usize = 256;
const LONGEST_WAIT: u32 = i32::MAX as u32 - 1;
/// `sync` and not the system's, for the lists made from now on.
static OURS: AtomicBool = AtomicBool::new(cfg!(not(windows)));

pub(super) type Object = *mut c_void;
/// One of the two libraries. The result of its functions is a `_Thrd_result`.
#[derive(Clone, Copy, PartialEq)]
pub(super) enum Provider {
    Ours,
    #[cfg(windows)]
    System,
}
#[cfg(windows)]
mod system {
    use super::Object;
    /// `_timespec64`
    #[repr(C)]
    #[derive(Default)]
    pub struct Time {
        pub seconds: i64,
        pub nanoseconds: i32,
    }
    pub const TIME_UTC: i32 = 1;
    unsafe extern "C" {
        pub fn _Cnd_init(out: *mut Object) -> i32;
        pub fn _Cnd_init_in_situ(c: Object);
        pub fn _Cnd_destroy_in_situ(c: Object);
        pub fn _Cnd_destroy(c: Object);
        pub fn _Cnd_wait(c: Object, m: Object) -> i32;
        pub fn _Cnd_timedwait(c: Object, m: Object, until: *const Time) -> i32;
        pub fn _Cnd_signal(c: Object) -> i32;
        pub fn _Cnd_broadcast(c: Object) -> i32;
        pub fn _Mtx_init(out: *mut Object, kind: i32) -> i32;
        pub fn _Mtx_init_in_situ(m: Object, kind: i32);
        pub fn _Mtx_destroy_in_situ(m: Object);
        pub fn _Mtx_destroy(m: Object);
        pub fn _Mtx_lock(m: Object) -> i32;
        pub fn _Mtx_trylock(m: Object) -> i32;
        pub fn _Mtx_unlock(m: Object) -> i32;
        pub fn _Mtx_current_owns(m: Object) -> i32;
        pub fn xtime_get(out: *mut Time, base: i32) -> i32;
    }
}
/// One function for both.
macro_rules! either {
    ($self:ident, $ours:expr, $system:expr) => {
        // SAFETY: the caller's: an object of this provider that is not destroyed before the end of the call.
        unsafe {
            match $self {
                Self::Ours => $ours,
                #[cfg(windows)]
                Self::System => $system,
            }
        }
    };
}
impl Provider {
    fn chosen() -> Self {
        #[cfg(windows)]
        if !OURS.load(Relaxed) {
            return Self::System;
        }
        Self::Ours
    }
    /// What the game's memory holds: `sync`'s, or the system's.
    pub fn of(ours: bool) -> Self {
        #[cfg(windows)]
        if !ours {
            return Self::System;
        }
        let _ = ours;
        Self::Ours
    }
    /// # Safety
    /// Room for an object of this kind, which it fills.
    pub unsafe fn begin(self, kind: Kind, o: Object, mutex_type: i32) {
        match kind {
            Kind::Condition => either!(self, sync::fgo_guest_condition_init(o.cast()), system::_Cnd_init_in_situ(o)),
            Kind::Mutex => either!(self, sync::fgo_guest_mutex_init(o.cast(), mutex_type), system::_Mtx_init_in_situ(o, mutex_type)),
        }
    }
    /// # Safety
    /// One that `begin` filled, and that nobody uses any more.
    pub unsafe fn end(self, kind: Kind, o: Object) {
        match kind {
            Kind::Condition => either!(self, sync::fgo_guest_condition_destroy(o.cast()), system::_Cnd_destroy_in_situ(o)),
            Kind::Mutex => either!(self, sync::fgo_guest_mutex_destroy(o.cast()), system::_Mtx_destroy_in_situ(o)),
        }
    }
    fn create(self, kind: Kind, mutex_type: i32) -> std::result::Result<Object, i32> {
        #[cfg(windows)]
        if self == Self::System {
            let mut object = null_mut();
            // SAFETY: room for a pointer.
            let result = unsafe {
                match kind {
                    Kind::Condition => system::_Cnd_init(&mut object),
                    Kind::Mutex => system::_Mtx_init(&mut object, mutex_type),
                }
            };
            return if result == sync::SUCCESS { Ok(object) } else { Err(result) };
        }
        // SAFETY: room for one, which it fills.
        Ok(unsafe {
            match kind {
                Kind::Condition => {
                    let c = Box::into_raw(Box::<sync::GuestCondition>::new_uninit());
                    sync::fgo_guest_condition_init(c.cast());
                    c.cast()
                }
                Kind::Mutex => {
                    let m = Box::into_raw(Box::<sync::GuestMutex>::new_uninit());
                    sync::fgo_guest_mutex_init(m.cast(), mutex_type);
                    m.cast()
                }
            }
        })
    }
    /// # Safety
    /// Here and below: `o`, `c` and `m` are objects of this provider, of their kind, that nobody destroys before the end of
    /// the call. This one: nobody uses it any more.
    unsafe fn destroy(self, kind: Kind, o: Object) {
        match kind {
            Kind::Condition => either!(
                self,
                {
                    sync::fgo_guest_condition_destroy(o.cast());
                    drop(Box::from_raw(o.cast::<sync::GuestCondition>()));
                },
                system::_Cnd_destroy(o)
            ),
            Kind::Mutex => either!(
                self,
                {
                    sync::fgo_guest_mutex_destroy(o.cast());
                    drop(Box::from_raw(o.cast::<sync::GuestMutex>()));
                },
                system::_Mtx_destroy(o)
            ),
        }
    }
    pub unsafe fn lock(self, m: Object) -> i32 {
        either!(self, sync::fgo_guest_mutex_lock(m.cast()), system::_Mtx_lock(m))
    }
    pub unsafe fn try_lock(self, m: Object) -> i32 {
        either!(self, sync::fgo_guest_mutex_trylock(m.cast()), system::_Mtx_trylock(m))
    }
    pub unsafe fn unlock(self, m: Object) -> i32 {
        either!(self, sync::fgo_guest_mutex_unlock(m.cast()), system::_Mtx_unlock(m))
    }
    pub unsafe fn mine(self, m: Object) -> i32 {
        either!(self, sync::fgo_guest_mutex_current_owns(m.cast()), system::_Mtx_current_owns(m))
    }
    pub unsafe fn signal(self, c: Object, all: bool) -> i32 {
        match all {
            true => either!(self, sync::fgo_guest_condition_broadcast(c.cast()), system::_Cnd_broadcast(c)),
            false => either!(self, sync::fgo_guest_condition_signal(c.cast()), system::_Cnd_signal(c)),
        }
    }
    pub unsafe fn signal_one(self, c: Object) -> i32 {
        // SAFETY: the caller's.
        unsafe { self.signal(c, false) }
    }
    pub unsafe fn signal_all(self, c: Object) -> i32 {
        // SAFETY: the caller's.
        unsafe { self.signal(c, true) }
    }
    /// None: the clock did not answer.
    pub unsafe fn wait(self, c: Object, m: Object, milliseconds: Option<u32>) -> Option<i32> {
        let Some(time) = milliseconds else {
            return Some(either!(self, sync::fgo_guest_condition_wait(c.cast(), m.cast()), system::_Cnd_wait(c, m)));
        };
        either!(self, Some(sync::fgo_guest_condition_wait_for(c.cast(), m.cast(), time)), {
            let mut until = system::Time::default();
            if system::xtime_get(&mut until, system::TIME_UTC) != system::TIME_UTC || !(0..1_000_000_000).contains(&until.nanoseconds) {
                return None;
            }
            let nanoseconds = until.nanoseconds + (time % 1000) as i32 * 1_000_000;
            until.seconds = until.seconds.checked_add(i64::from(time / 1000) + i64::from(nanoseconds / 1_000_000_000))?;
            until.nanoseconds = nanoseconds % 1_000_000_000;
            Some(system::_Cnd_timedwait(c, m, &until))
        })
    }
}

/// The number is `FGO_BOOT_THREAD_OBJECT_...`.
#[derive(Clone, Copy, PartialEq)]
pub(super) enum Kind {
    Condition = 1,
    Mutex = 2,
}
#[derive(Clone, Copy)]
struct Entry {
    object: Object,
    kind: Kind,
    mutex_type: i32,
    /// The calls that are in it now.
    active: u32,
    /// The locks that `owner` has.
    depth: u32,
    owner: u32,
}
/// `fgo_boot_thread_primitives_stats`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Stats {
    version: u32,
    conditions_live: u32,
    mutexes_live: u32,
    operations_active: u32,
    allocated: u64,
    released: u64,
    waits: u64,
    signals: u64,
    broadcasts: u64,
}
struct List {
    /// None: free for another. One keeps its place while a call is in it.
    entries: Vec<Option<Entry>>,
    stats: Stats,
}
// SAFETY: the objects are for any thread.
unsafe impl Send for List {}
/// `fgo_boot_thread_primitives`
pub struct Primitives {
    owner: u32,
    provider: Provider,
    list: Mutex<List>,
}
/// What the game's library answers, and whether that is a success.
type Answer = (i32, Status);
fn answer(result: i32) -> Answer {
    (result, if result == sync::SUCCESS { Status::Ok } else { Status::DriverError })
}

impl List {
    fn find(&self, object: Object, kind: Kind) -> Result<usize> {
        let same = |e: &Option<Entry>| e.as_ref().is_some_and(|e| e.object == object && e.kind == kind);
        self.entries.iter().position(same).ok_or(Status::Invalid)
    }
    /// One that `find` gave, and that cannot have gone since.
    fn at(&mut self, at: usize) -> &mut Entry {
        self.entries[at].as_mut().expect("an entry in use")
    }
    fn live(&mut self) -> impl Iterator<Item = &mut Entry> {
        self.entries.iter_mut().flatten()
    }
    /// The locks of this thread. One that cannot be released stays.
    fn release_mine(&mut self, provider: Provider) -> Status {
        let (me, mut outcome) = (thread_id(), Status::Ok);
        for e in self.live().filter(|e| e.kind == Kind::Mutex && e.owner == me) {
            while e.depth != 0 {
                // SAFETY: in the list, so it is there.
                if unsafe { provider.mine(e.object) == 0 || provider.unlock(e.object) != sync::SUCCESS } {
                    outcome = Status::DriverError;
                    break;
                }
                e.depth -= 1;
            }
            if e.depth == 0 {
                e.owner = 0;
            }
        }
        outcome
    }
}
impl Primitives {
    fn list(&self) -> MutexGuard<'_, List> {
        self.list.lock().unwrap_or_else(PoisonError::into_inner)
    }
    /// For its owner: destroys what is there, except when a call or another thread's lock is in it.
    fn empty(&self) -> Status {
        let (me, mut list) = (thread_id(), self.list());
        if list.live().any(|e| e.active != 0 || (e.depth != 0 && e.owner != me)) {
            return Status::Unavailable;
        }
        for at in 0..list.entries.len() {
            let Some(e) = &mut list.entries[at] else { continue };
            // SAFETY: in the list, and nobody is in it.
            unsafe {
                while e.depth != 0 {
                    if self.provider.unlock(e.object) != sync::SUCCESS {
                        return Status::DriverError;
                    }
                    e.depth -= 1;
                }
                self.provider.destroy(e.kind, e.object);
            }
            list.entries[at] = None;
            list.stats.released += 1;
        }
        Status::Ok
    }
    /// `out` is the game's: the new object, when there was an answer of the library. None: it was already one of ours.
    fn create(&self, kind: Kind, mutex_type: i32, out: &mut Object) -> Option<Answer> {
        let mut list = self.list();
        if list.live().any(|e| e.object == *out) {
            return None;
        }
        let base = mutex_type & !sync::RECURSIVE;
        if kind == Kind::Mutex && ![sync::PLAIN, sync::TRY, sync::TIMED, sync::TRY | sync::TIMED].contains(&base) {
            return Some((sync::ERROR, Status::Unavailable));
        }
        let at = list.entries.iter().position(Option::is_none).unwrap_or(list.entries.len());
        if at == CAPACITY {
            return Some((sync::NO_MEMORY, Status::Unavailable));
        }
        *out = null_mut();
        *out = match self.provider.create(kind, mutex_type) {
            Err(result) => return Some(answer(result)),
            Ok(object) if object.is_null() => return Some((sync::SUCCESS, Status::DriverError)),
            Ok(object) => object,
        };
        if at == list.entries.len() {
            list.entries.push(None);
        }
        list.entries[at] = Some(Entry { object: *out, kind, mutex_type, active: 0, depth: 0, owner: 0 });
        list.stats.allocated += 1;
        Some(answer(sync::SUCCESS))
    }
    fn destroy(&self, kind: Kind, object: Object) -> Result<()> {
        let mut list = self.list();
        let at = list.find(object, kind)?;
        let e = list.at(at);
        if e.active != 0 || e.depth != 0 {
            return Err(Status::Unavailable);
        }
        list.entries[at] = None;
        list.stats.released += 1;
        // SAFETY: it was in the list, and nobody is in it.
        unsafe { self.provider.destroy(kind, object) }
        Ok(())
    }
    /// The library's own lock is taken without ours. None in the answer's place: nothing was asked of it.
    fn lock(&self, object: Object, attempt: bool) -> Result<Answer> {
        let mut list = self.list();
        let at = list.find(object, Kind::Mutex)?;
        let e = list.at(at);
        if e.active == u32::MAX || e.depth == u32::MAX {
            return Err(Status::Unavailable);
        }
        if attempt && e.mutex_type & (sync::TRY | sync::TIMED) == 0 {
            return Ok((sync::ERROR, Status::Unavailable));
        }
        e.active += 1;
        drop(list);
        // SAFETY: `active` keeps it there.
        let result = unsafe { if attempt { self.provider.try_lock(object) } else { self.provider.lock(object) } };
        let mut list = self.list();
        let e = list.at(at);
        e.active -= 1;
        if result == sync::SUCCESS {
            (e.depth, e.owner) = (e.depth + 1, thread_id());
        }
        Ok(answer(result))
    }
    fn unlock(&self, object: Object) -> Result<Answer> {
        let mut list = self.list();
        let at = list.find(object, Kind::Mutex)?;
        let e = list.at(at);
        if e.depth == 0 || e.owner != thread_id() {
            return Err(Status::Invalid);
        }
        // SAFETY: in the list, and this thread's.
        let result = unsafe { self.provider.unlock(object) };
        if result == sync::SUCCESS {
            e.depth -= 1;
            if e.depth == 0 {
                e.owner = 0;
            }
        }
        Ok(answer(result))
    }
    fn mine(&self, object: Object) -> Result<Answer> {
        let list = self.list();
        list.find(object, Kind::Mutex)?;
        // SAFETY: in the list, which nobody changes meanwhile.
        Ok((unsafe { self.provider.mine(object) }, Status::Ok))
    }
    fn wait(&self, condition: Object, mutex: Object, milliseconds: Option<u32>) -> Result<Answer> {
        if milliseconds.is_some_and(|ms| ms > LONGEST_WAIT) {
            return Err(Status::Invalid);
        }
        let mut list = self.list();
        let (c, m) = (list.find(condition, Kind::Condition)?, list.find(mutex, Kind::Mutex)?);
        if list.at(m).depth != 1 || list.at(m).owner != thread_id() {
            return Err(Status::Invalid);
        }
        if list.at(c).active == u32::MAX || list.at(m).active == u32::MAX {
            return Err(Status::Unavailable);
        }
        list.at(c).active += 1;
        let e = list.at(m);
        (e.active, e.depth, e.owner) = (e.active + 1, 0, 0);
        list.stats.waits += 1;
        drop(list);
        // SAFETY: `active` keeps both there; the mutex is this thread's, once.
        let result = unsafe { self.provider.wait(condition, mutex, milliseconds) };
        let mut list = self.list();
        list.at(c).active -= 1;
        let e = list.at(m);
        (e.active, e.depth, e.owner) = (e.active - 1, 1, thread_id());
        Ok(result.map_or((sync::ERROR, Status::DriverError), answer))
    }
    fn signal(&self, condition: Object, all: bool) -> Result<Answer> {
        let mut list = self.list();
        list.find(condition, Kind::Condition)?;
        // SAFETY: in the list, which nobody changes meanwhile.
        let result = unsafe { self.provider.signal(condition, all) };
        if result == sync::SUCCESS {
            let s = &mut list.stats;
            *if all { &mut s.broadcasts } else { &mut s.signals } += 1;
        }
        Ok(answer(result))
    }
    /// The end of a game that was stopped: this thread's locks are released and everyone who waits is woken.
    fn prepare_stop(&self) -> Status {
        let mut list = self.list();
        let mut outcome = list.release_mine(self.provider);
        for at in 0..list.entries.len() {
            let Some(e) = list.entries[at].filter(|e| e.kind == Kind::Condition) else { continue };
            // SAFETY: in the list, which nobody changes meanwhile.
            match unsafe { self.provider.signal(e.object, true) } {
                sync::SUCCESS => list.stats.broadcasts += 1,
                _ => outcome = Status::DriverError,
            }
        }
        outcome
    }
    fn stats(&self) -> Stats {
        let mut list = self.list();
        let mut s = Stats { version: 1, ..list.stats };
        for e in list.live() {
            *if e.kind == Kind::Mutex { &mut s.mutexes_live } else { &mut s.conditions_live } += 1;
            s.operations_active = s.operations_active.wrapping_add(e.active);
        }
        s
    }
}

pub(super) mod ffi {
    use super::*;

    /// Before `create`; elsewhere than on Windows there is no choice.
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_boot_thread_primitives_select_owned(owned: i32) {
        OURS.store(owned != 0 || cfg!(not(windows)), Relaxed);
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_boot_thread_primitives_owned_provider() -> i32 {
        OURS.load(Relaxed).into()
    }
    /// # Safety
    /// Every function here: pointers are null or valid for what they are, except the game's objects, which may be anything;
    /// a list is null or from here and not yet destroyed. When it is destroyed no other call is in it.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_create(out: *mut *mut Primitives) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        let list = Mutex::new(List { entries: Vec::new(), stats: Stats::default() });
        // SAFETY: the caller's promise.
        unsafe { out.write(Box::into_raw(Box::new(Primitives { owner: thread_id(), provider: Provider::chosen(), list }))) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_destroy(p: *mut Primitives) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(list) = p.as_ref().filter(|p| p.owner == thread_id()) else { return Status::Invalid };
            let outcome = list.empty();
            if outcome == Status::Ok {
                drop(Box::from_raw(p));
            }
            outcome
        }
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_release_current_locks(p: *const Primitives) -> Status {
        // SAFETY: the caller's promise.
        unsafe { p.as_ref() }.map_or(Status::Invalid, |p| p.list().release_mine(p.provider))
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_prepare_stop(p: *const Primitives) -> Status {
        // SAFETY: the caller's promise.
        unsafe { p.as_ref() }.filter(|p| p.owner == thread_id()).map_or(Status::Invalid, Primitives::prepare_stop)
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_snapshot(p: *const Primitives, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        let (Some(p), false) = (unsafe { p.as_ref() }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        unsafe { out.write(p.stats()) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_thread_primitives_owns(p: *const Primitives, object: *const c_void, kind: u32) -> u32 {
        let kind = match kind {
            1 => Kind::Condition,
            2 => Kind::Mutex,
            _ => return 0,
        };
        // SAFETY: the caller's promise.
        unsafe { p.as_ref() }.is_some_and(|p| p.list().find(object.cast_mut(), kind).is_ok()).into()
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    unsafe fn create(p: *const Primitives, kind: Kind, mutex_type: i32, out: *mut Object, result: *mut i32) -> Status {
        // SAFETY: the caller's.
        unsafe {
            let (Some(p), false, false) = (p.as_ref(), out.is_null(), result.is_null()) else { return Status::Invalid };
            let before = out.read(); /* the game's, which may be anything */
            let mut object = before;
            let answer = p.create(kind, mutex_type, &mut object);
            if object != before {
                out.write(object);
            }
            answer.map_or(Status::Invalid, |(r, status)| {
                result.write(r);
                status
            })
        }
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    unsafe fn ask(p: *const Primitives, result: *mut i32, call: impl FnOnce(&Primitives) -> Result<Answer>) -> Status {
        // SAFETY: the caller's.
        let (Some(p), false) = (unsafe { p.as_ref() }, result.is_null()) else { return Status::Invalid };
        match call(p) {
            Ok((r, status)) => {
                // SAFETY: the caller's.
                unsafe { result.write(r) }
                status
            }
            Err(status) => status,
        }
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_cnd_init(p: *const Primitives, out: *mut Object, result: *mut i32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { create(p, Kind::Condition, 0, out, result) }
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_mtx_init(p: *const Primitives, mutex_type: i32, out: *mut Object, result: *mut i32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { create(p, Kind::Mutex, mutex_type, out, result) }
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_cnd_destroy(p: *const Primitives, o: Object) -> Status {
        // SAFETY: the caller's promise.
        unsafe { p.as_ref() }.ok_or(Status::Invalid).and_then(|p| p.destroy(Kind::Condition, o)).into()
    }
    /// # Safety
    /// See `fgo_boot_thread_primitives_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_mtx_destroy(p: *const Primitives, o: Object) -> Status {
        // SAFETY: the caller's promise.
        unsafe { p.as_ref() }.ok_or(Status::Invalid).and_then(|p| p.destroy(Kind::Mutex, o)).into()
    }
    macro_rules! asks {
        ($($name:ident($($arg:ident: $kind:ty),*) => |$p:ident| $call:expr;)*) => {$(
            /// # Safety
            /// See `fgo_boot_thread_primitives_create`.
            #[unsafe(no_mangle)]
            pub unsafe extern "C" fn $name(p: *const Primitives, $($arg: $kind,)* result: *mut i32) -> Status {
                // SAFETY: the caller's promise.
                unsafe { ask(p, result, |$p| $call) }
            }
        )*};
    }
    asks! {
        fgo_boot_mtx_lock(m: Object) => |p| p.lock(m, false);
        fgo_boot_mtx_trylock(m: Object) => |p| p.lock(m, true);
        fgo_boot_mtx_unlock(m: Object) => |p| p.unlock(m);
        fgo_boot_mtx_current_owns(m: Object) => |p| p.mine(m);
        fgo_boot_cnd_wait(c: Object, m: Object) => |p| p.wait(c, m, None);
        fgo_boot_cnd_wait_for(c: Object, m: Object, milliseconds: u32) => |p| p.wait(c, m, Some(milliseconds));
        fgo_boot_cnd_signal(c: Object) => |p| p.signal(c, false);
        fgo_boot_cnd_broadcast(c: Object) => |p| p.signal(c, true);
    }
}
