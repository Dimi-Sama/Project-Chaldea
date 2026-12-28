//! What the log says of the game's 32 sound cues while the game closes (contract:
//! `src/guest/boot/executor/guest_closing.h`): each has a thread, which the game's main thread stops under a lock and waits
//! for. Only read.
use std::{
    ffi::{CString, c_char, c_void},
    fmt::Arguments,
};

/// Where the image names the sound engine's object, which holds the cues.
const ENGINE: u64 = 0x1f0_ae70;
const FIRST: u64 = 0x1310;
const APART: u64 = 0x108;
const CUES: u32 = 32;
/* of a cue: stop, command, its thread {handle, id}, its lock, a flag */
const THREAD: u64 = 8;
const LOCK: u64 = 0x10;
const FLAG: u64 = 0xf8;
const PHASES: [&str; 5] = ["mutex-before", "mutex-after", "join-before", "join-wait-1000ms", "joined"];

/// `fgo_closing_thread`
#[repr(C)]
#[derive(Clone, Copy)]
struct Thread {
    cpu: i32,
    closed: i32,
    creator: u32,
    finished: u32,
    joined: u32,
    join_pending: u32,
}
/// What is said of a thread that is not known.
const UNKNOWN: Thread = Thread { cpu: -1, closed: -1, creator: 0, finished: 0, joined: 0, join_pending: 0 };
/// `fgo_closing_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    read: unsafe extern "C" fn(u64, *mut c_void, u32) -> u32,
    thread: unsafe extern "C" fn(u64, *mut Thread) -> u32,
    image: u64,
}
// SAFETY (all of them): `fgo_closing_create`'s caller promises that the host's functions can be called; they write no more than
// they are given room for, which is numbers.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn read<const N: usize>(&self, at: u64) -> Option<[u8; N]> {
        let mut bytes = [0; N];
        (unsafe { (self.read)(at, bytes.as_mut_ptr().cast(), N as u32) } != 0).then_some(bytes)
    }
    fn word(&self, at: u64) -> Option<u32> {
        self.read(at).map(u32::from_le_bytes)
    }
    fn address(&self, at: u64) -> Option<u64> {
        self.read(at).map(u64::from_le_bytes)
    }
    fn thread(&self, handle: u64) -> Option<Thread> {
        let mut thread = UNKNOWN;
        (unsafe { (self.thread)(handle, &mut thread) } != 0).then_some(thread)
    }
    fn first_cue(&self) -> Option<u64> {
        self.address(self.image + ENGINE).filter(|engine| *engine != 0 && *engine <= u64::MAX - 0x3410).map(|engine| engine + FIRST)
    }
    /// None: it cannot be read.
    fn state(&self, cue: u64) -> Option<State> {
        let (stop, command) = (self.word(cue)?, self.word(cue.wrapping_add(4))?);
        let (thread, flag) = (self.address(cue.wrapping_add(THREAD))?, self.word(cue.wrapping_add(FLAG))?);
        let thread = Some(thread).filter(|at| *at != 0).and_then(|at| self.read::<16>(at));
        Some(State { stop, command, flag, thread: thread.map(|t| u64::from_le_bytes(std::array::from_fn(|i| t[i]))) })
    }
}
/// What a cue holds now; `thread`: the handle, if it can be read.
struct State {
    stop: u32,
    command: u32,
    flag: u32,
    thread: Option<u64>,
}
/// `fgo_closing_cue`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Cue {
    address: u64,
    index: u32,
}
/// `fgo_closing`
pub struct Closing {
    host: Host,
    told: [[bool; PHASES.len()]; CUES as usize],
}
impl Closing {
    fn of_lock(&self, object: u64) -> Option<Cue> {
        let first = self.host.first_cue()?;
        let from = object.checked_sub(first + LOCK).filter(|from| from % APART == 0 && from / APART < u64::from(CUES))?;
        let cue = Cue { address: first + from, index: (from / APART) as u32 };
        self.host.state(cue.address).map(|_| cue)
    }
    fn of_thread(&self, handle: u64) -> Option<Cue> {
        let first = self.host.first_cue()?;
        let mut cues = (0..CUES).map(|index| Cue { address: first + u64::from(index) * APART, index });
        cues.find(|cue| self.host.state(cue.address).and_then(|state| state.thread) == Some(handle))
    }
    fn tell(&mut self, cue: Cue, phase: u32, result: i32, handle: u64) {
        let Some(told) = self.told.get_mut(cue.index as usize).and_then(|cue| cue.get_mut(phase as usize)) else { return };
        if std::mem::replace(told, true) {
            return;
        }
        let (index, phase) = (cue.index, PHASES[phase as usize]);
        let Some(state) = self.host.state(cue.address) else {
            self.host.log(format_args!("portable.shutdown.audio_slot slot={index} phase={phase} readable=0 result={result}"));
            return;
        };
        let handle = if handle != 0 { Some(handle) } else { state.thread };
        let thread = handle.and_then(|handle| self.host.thread(handle));
        let Thread { cpu, closed, creator, finished, joined, join_pending } = thread.unwrap_or(UNKNOWN);
        let State { stop, command, flag, .. } = state;
        self.host.log(format_args!(
            "portable.shutdown.audio_slot slot={index} phase={phase} readable=1 stop={stop} command={command} flag_f8={flag} thread_readable={} target_known={} target_cpu={cpu} creator_rva={creator:x} finished={finished} joined={joined} join_pending={join_pending} closed={closed} result={result}",
            u32::from(state.thread.is_some()),
            u32::from(thread.is_some())
        ));
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// Every function here: what is null is allowed; the rest comes from `fgo_closing_create`, is used by one thread at a time and
    /// keeps the header's promises.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_closing_create(host: *const Host) -> *mut Closing {
        // SAFETY: the caller's promise.
        let host = unsafe { host.as_ref() };
        host.map_or(std::ptr::null_mut(), |host| Box::into_raw(Box::new(Closing { host: *host, told: Default::default() })))
    }
    /// # Safety
    /// See `fgo_closing_create`; not used afterwards.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_closing_destroy(closing: *mut Closing) {
        if !closing.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(closing) });
        }
    }
    /// # Safety
    /// Room for a cue.
    unsafe fn give(found: Option<Cue>, out: *mut Cue) -> u32 {
        // SAFETY: the caller's promise.
        found.map(|cue| unsafe { out.write(cue) }).is_some().into()
    }
    /// # Safety
    /// See `fgo_closing_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_closing_of_lock(closing: *const Closing, object: u64, out: *mut Cue) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { give(closing.as_ref().and_then(|closing| closing.of_lock(object)), out) }
    }
    /// # Safety
    /// See `fgo_closing_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_closing_of_thread(closing: *const Closing, handle: u64, out: *mut Cue) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { give(closing.as_ref().and_then(|closing| closing.of_thread(handle)), out) }
    }
    /// # Safety
    /// See `fgo_closing_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_closing_tell(closing: *mut Closing, cue: *const Cue, phase: u32, result: i32, handle: u64) {
        // SAFETY: the caller's promise.
        if let (Some(closing), Some(cue)) = unsafe { (closing.as_mut(), cue.as_ref()) } {
            closing.tell(*cue, phase, result, handle);
        }
    }
}
