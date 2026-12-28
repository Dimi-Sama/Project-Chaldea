//! The game's calls on the mutexes and conditions of its C++ library (contract: `src/guest/boot/executor/guest_locks.h`).
//!
//! An object is one that the library made (`primitives` has the list), or stands in the game's own memory: then it is known
//! here from its initialisation to its end. The game asks for a lock thousands of times per picture: the usual way through is
//! short.
use super::{
    eh::machine::{Cpu, Machine, RAX, RCX, RDX},
    primitives::{Kind, Object, Primitives, Provider, ffi::*},
    sync,
};
use crate::Status;
use std::{
    cell::RefCell,
    collections::BTreeMap,
    ffi::{CStr, c_char, c_void},
    ptr::null_mut,
    sync::{
        PoisonError, RwLock,
        atomic::{AtomicU64, Ordering::Relaxed},
    },
};

/// The size of a condition and of a mutex in the game's memory.
const CONDITION_BYTES: u32 = 72;
const MUTEX_BYTES: u32 = 80;
/// How long a wait lasts before it is looked at whether the run ends.
const SLICE_MS: u32 = 100;

/// `fgo_guest_locks`: the objects in the game's memory, by address.
#[derive(Default)]
pub struct Locks(RwLock<BTreeMap<u64, Kind>>);
impl Locks {
    fn kind(&self, at: u64) -> Option<Kind> {
        self.0.read().unwrap_or_else(PoisonError::into_inner).get(&at).copied()
    }
    fn set(&self, at: u64, kind: Option<Kind>) {
        let mut all = self.0.write().unwrap_or_else(PoisonError::into_inner);
        match kind {
            Some(kind) => all.insert(at, kind),
            None => all.remove(&at),
        };
    }
}
thread_local! {
    /// The mutexes in the game's memory that this thread holds, and how many times. One that it has released is not here: its
    /// memory may be gone.
    static HELD: RefCell<Vec<(u64, u32)>> = const { RefCell::new(Vec::new()) };
}
fn taken(mutex: u64) {
    HELD.with_borrow_mut(|held| match held.iter_mut().find(|(at, _)| *at == mutex) {
        Some((_, times)) => *times += 1,
        None => held.push((mutex, 1)),
    })
}
fn released(mutex: u64) {
    HELD.with_borrow_mut(|held| {
        if let Some(i) = held.iter().position(|(at, _)| *at == mutex) {
            held[i].1 -= 1;
            if held[i].1 == 0 {
                held.swap_remove(i);
            }
        }
    })
}

/// `fgo_guest_locks_host`
#[repr(C)]
pub struct Host {
    locks: *const Locks,
    primitives: *const Primitives,
    unwritable: unsafe extern "C" fn(*const c_void, u32) -> *const c_char,
    stopping: unsafe extern "C" fn() -> u32,
    slices: *const AtomicU64,
    owned_runtime: u32,
    resume: u32,
}
enum Trouble {
    Unavailable,
    Rejected(*const c_char),
    Stopping,
}
type Done<T = ()> = Result<T, Trouble>;
fn rejected(reason: &'static CStr) -> Trouble {
    Trouble::Rejected(reason.as_ptr())
}

struct Call<'a> {
    m: Machine,
    host: &'a Host,
    locks: &'a Locks,
}
impl Call<'_> {
    fn object(&self) -> u64 {
        self.m.general(RCX)
    }
    fn answer(&self, result: i32) -> Done {
        self.m.set_general(RAX, result as u32 as u64);
        Ok(())
    }
    fn provider(&self) -> Provider {
        Provider::of(self.host.owned_runtime != 0)
    }
    /// Whether the library made it.
    fn made(&self, object: u64, kind: Kind) -> bool {
        // SAFETY: the promise of `fgo_guest_locks_call`; the object is only compared.
        unsafe { fgo_boot_thread_primitives_owns(self.host.primitives, object as *const c_void, kind as u32) != 0 }
    }
    /// In the game's memory, or there is none.
    fn here(&self, object: u64, kind: Kind) -> Done {
        if self.locks.kind(object) == Some(kind) { Ok(()) } else { Err(Trouble::Unavailable) }
    }
    /// What a call on a made object left, when there was an answer.
    fn served(status: Status, result: i32) -> Done<i32> {
        if matches!(status, Status::Ok | Status::DriverError) { Ok(result) } else { Err(Trouble::Unavailable) }
    }

    fn make(&self, kind: Kind) -> Done {
        let (mut object, mut result): (Object, i32) = (null_mut(), -1);
        // SAFETY: the promise of `fgo_guest_locks_call`.
        let status = unsafe {
            match kind {
                Kind::Condition => fgo_boot_cnd_init(self.host.primitives, &mut object, &mut result),
                Kind::Mutex => fgo_boot_mtx_init(self.host.primitives, self.m.general(RDX) as i32, &mut object, &mut result),
            }
        };
        let result = Self::served(status, result)?;
        let to = self.object();
        if to == 0 {
            return Err(Trouble::Unavailable);
        }
        self.m.memory.set(to, object as u64);
        self.answer(result)
    }
    fn unmake(&self, kind: Kind) -> Done {
        let (primitives, object) = (self.host.primitives, self.object() as Object);
        // SAFETY: the promise of `fgo_guest_locks_call`.
        let status = unsafe { if kind == Kind::Mutex { fgo_boot_mtx_destroy(primitives, object) } else { fgo_boot_cnd_destroy(primitives, object) } };
        if status == Status::Ok { Ok(()) } else { Err(Trouble::Unavailable) }
    }
    fn writable(&self, kind: Kind) -> Done {
        let bytes = if kind == Kind::Mutex { MUTEX_BYTES } else { CONDITION_BYTES };
        // SAFETY: the promise of `fgo_guest_locks_call`.
        let reason = unsafe { (self.host.unwritable)(self.object() as *const c_void, bytes) };
        if reason.is_null() { Ok(()) } else { Err(Trouble::Rejected(reason)) }
    }
    fn begin(&self, kind: Kind) -> Done {
        self.writable(kind)?;
        let object = self.object();
        if self.locks.kind(object).is_some() {
            return Err(rejected(c"already-in-situ"));
        }
        if self.made(object, Kind::Condition) || self.made(object, Kind::Mutex) {
            return Err(rejected(c"already-dynamic"));
        }
        // SAFETY: room for one, that can be written and that is in no use.
        unsafe { self.provider().begin(kind, object as Object, self.m.general(RDX) as i32) };
        self.locks.set(object, Some(kind));
        Ok(())
    }
    fn end(&self, kind: Kind) -> Done {
        self.writable(kind)?;
        let object = self.object();
        if self.locks.kind(object) != Some(kind) {
            return Err(rejected(c"unknown-object"));
        }
        // SAFETY: one of this kind; that nobody uses it any more is the game's promise to its library.
        unsafe { self.provider().end(kind, object as Object) };
        self.locks.set(object, None);
        Ok(())
    }

    /// One call on a mutex or a condition: `made` for one that the library made, `here` for one in the game's memory.
    fn on(
        &self,
        kind: Kind,
        made: unsafe extern "C" fn(*const Primitives, Object, *mut i32) -> Status,
        here: unsafe fn(Provider, Object) -> i32,
    ) -> Done<Option<i32>> {
        let object = self.object();
        if self.made(object, kind) {
            let mut result = -1;
            // SAFETY: the promise of `fgo_guest_locks_call`.
            let status = unsafe { made(self.host.primitives, object as Object, &mut result) };
            self.answer(Self::served(status, result)?)?;
            return Ok(None);
        }
        self.here(object, kind)?;
        // SAFETY: one of this kind, which the game does not destroy during the call.
        let result = unsafe { here(self.provider(), object as Object) };
        self.answer(result)?;
        Ok(Some(result))
    }
    /// A wait may end before the condition was signalled, and the game looks again: so one whose time ended says that it was
    /// woken. If it went on here, a signal between two slices would be lost.
    fn wait(&self) -> Done {
        let (condition, mutex) = (self.object(), self.m.general(RDX));
        let made = self.made(condition, Kind::Condition);
        if made != self.made(mutex, Kind::Mutex) {
            return Err(Trouble::Unavailable);
        }
        if !made {
            self.here(condition, Kind::Condition)?;
            self.here(mutex, Kind::Mutex)?;
        }
        let (c, m) = (condition as Object, mutex as Object);
        loop {
            // SAFETY: the promise of `fgo_guest_locks_call`.
            if unsafe { (self.host.stopping)() } != 0 {
                return Err(Trouble::Stopping);
            }
            let result = if made {
                let mut result = -1;
                // SAFETY: the same.
                let status = unsafe { fgo_boot_cnd_wait_for(self.host.primitives, c, m, SLICE_MS, &mut result) };
                Self::served(status, result)?
            } else {
                // SAFETY: a condition and a mutex, which the game does not destroy during the call, and which it holds.
                unsafe { self.provider().wait(c, m, Some(SLICE_MS)) }.ok_or(Trouble::Unavailable)?
            };
            if result != sync::TIMED_OUT {
                return self.answer(result);
            }
            if self.host.resume != 0 {
                // SAFETY: the promise of `fgo_guest_locks_call`.
                unsafe { &*self.host.slices }.fetch_add(1, Relaxed);
                return self.answer(sync::SUCCESS);
            }
        }
    }
    /// By the number of the header.
    fn serve(&self, call: u32) -> Done {
        use Kind::{Condition, Mutex};
        match call {
            0 => self.make(Condition),
            1 => self.unmake(Condition),
            2 => self.make(Mutex),
            3 => self.unmake(Mutex),
            4 => self.begin(Condition),
            5 => self.end(Condition),
            6 => self.begin(Mutex),
            7 => self.end(Mutex),
            8 | 9 => {
                let result =
                    if call == 8 { self.on(Mutex, fgo_boot_mtx_lock, Provider::lock) } else { self.on(Mutex, fgo_boot_mtx_trylock, Provider::try_lock) };
                if result? == Some(sync::SUCCESS) {
                    taken(self.object());
                }
                Ok(())
            }
            10 => {
                if self.on(Mutex, fgo_boot_mtx_unlock, Provider::unlock)? == Some(sync::SUCCESS) {
                    released(self.object());
                }
                Ok(())
            }
            11 => self.on(Mutex, fgo_boot_mtx_current_owns, Provider::mine).map(|_| ()),
            12 => self.on(Condition, fgo_boot_cnd_signal, Provider::signal_one).map(|_| ()),
            13 => self.on(Condition, fgo_boot_cnd_broadcast, Provider::signal_all).map(|_| ()),
            14 => self.wait(),
            _ => Err(Trouble::Unavailable),
        }
    }
}

mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_locks_create() -> *mut Locks {
        Box::into_raw(Box::default())
    }
    /// # Safety
    /// From `fgo_guest_locks_create`, or null; nobody uses it any more.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_locks_destroy(locks: *mut Locks) {
        if !locks.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(locks) });
        }
    }
    /// # Safety
    /// The calling thread's state, with addresses of the game; a host with its lists, whose functions can be called; room for the
    /// reason.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_locks_call(call: u32, cpu: *mut Cpu, host: *const Host, reason: *mut *const c_char) -> u32 {
        // SAFETY: the caller's.
        let served = unsafe { Call { m: Machine::new(cpu), host: &*host, locks: &*(*host).locks } };
        match served.serve(call) {
            Ok(()) => 0,
            Err(Trouble::Unavailable) => 1,
            Err(Trouble::Rejected(why)) => {
                // SAFETY: the caller's.
                unsafe { reason.write(why) };
                2
            }
            Err(Trouble::Stopping) => 3,
        }
    }
    /// # Safety
    /// What the thread holds is still there: the game ended its work, not its memory.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_locks_release_mine(owned_runtime: u32) -> u32 {
        let provider = Provider::of(owned_runtime != 0);
        let mut all = true;
        for (mutex, times) in HELD.take() {
            // SAFETY: the caller's.
            all &= (0..times).all(|_| unsafe { provider.unlock(mutex as Object) } == sync::SUCCESS);
        }
        all.into()
    }
    /// # Safety
    /// From `fgo_guest_locks_create`; what it knows is still there.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_locks_wake(locks: *const Locks, owned_runtime: u32) {
        // SAFETY: the caller's.
        let all = unsafe { &*locks }.0.read().unwrap_or_else(PoisonError::into_inner);
        for (&at, _) in all.iter().filter(|(_, kind)| **kind == Kind::Condition) {
            // SAFETY: the same.
            unsafe { Provider::of(owned_runtime != 0).signal(at as Object, true) };
        }
    }
    /// `fgo_guest_lock_entry`
    #[repr(C)]
    struct Entry {
        object: *mut c_void,
        kind: u32,
        zero: u32,
    }
    /// # Safety
    /// From `fgo_guest_locks_create`; room for `room` entries.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_locks_snapshot(locks: *const Locks, out: *mut Entry, room: usize) -> usize {
        // SAFETY: the caller's.
        let all = unsafe { &*locks }.0.read().unwrap_or_else(PoisonError::into_inner);
        for (i, (&at, &kind)) in all.iter().take(room).enumerate() {
            // SAFETY: the same.
            unsafe { out.add(i).write(Entry { object: at as *mut c_void, kind: kind as u32, zero: 0 }) };
        }
        all.len()
    }
}
