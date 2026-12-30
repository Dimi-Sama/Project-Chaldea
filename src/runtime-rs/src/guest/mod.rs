//! What the game's translated code runs on (contracts: `src/guest/boot`): its C
//! runtime, its threads, its locks, its shared memory, its C++ exceptions, its
//! jumps out of functions, its program file, and the lists of its draws.
pub mod answers;
pub mod binding;
pub mod buffers;
pub mod cadence;
pub mod camera;
pub mod closing;
pub mod commands;
pub mod controls;
pub mod layer;
pub mod creation;
pub mod crt;
pub mod drawing;
pub mod eh;
pub mod errors;
pub mod files;
pub mod game_module;
pub mod gestures;
pub mod frames;
pub mod journal;
pub mod jumps;
pub mod handles;
pub mod locks;
pub mod menu;
pub mod memory;
pub mod patches;
pub mod places;
pub mod play;
pub mod primitives;
pub mod network;
#[cfg(windows)]
pub mod program;
pub mod session;
#[cfg(windows)]
pub mod regions;
pub mod scale;
pub mod snapshot;
pub mod sound;
pub mod streams;
pub mod sync;
pub mod threads;
pub mod timing;
pub mod player;
pub mod watch;
pub mod windows;
pub mod witness;
pub mod workers;

/// The system's number of this thread: what the game gets from `GetCurrentThreadId`.
#[cfg(windows)]
pub(crate) fn thread_id() -> u32 {
    #[link(name = "kernel32")]
    unsafe extern "system" {
        safe fn GetCurrentThreadId() -> u32;
    }
    GetCurrentThreadId()
}
/// The console's number of this thread: the kernel's.
#[cfg(fgo_ps5)]
pub(crate) fn thread_id() -> u32 {
    unsafe extern "C" {
        safe fn pthread_getthreadid_np() -> i32;
    }
    thread_local!(static ID: u32 = pthread_getthreadid_np() as u32);
    ID.with(|id| *id)
}
#[cfg(not(any(windows, fgo_ps5)))]
pub(crate) fn thread_id() -> u32 {
    use std::ffi::c_long;
    unsafe extern "C" {
        fn syscall(number: c_long, ...) -> c_long;
    }
    /// `SYS_gettid`; the C library's own name for it is too new for the systems that we want to run on.
    const GETTID: c_long = if cfg!(target_arch = "x86_64") { 186 } else { 178 };
    // SAFETY: it takes nothing and only gives a number.
    thread_local!(static ID: u32 = unsafe { syscall(GETTID) } as u32);
    ID.with(|id| *id)
}
