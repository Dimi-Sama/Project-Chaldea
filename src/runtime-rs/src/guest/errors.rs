//! The errors that Microsoft's C++ library throws for the game (contract: `src/guest/boot/executor/guest_msvcp.h`):
//! `std::_Xlength_error` and its like. The game has to see an exception of its own: an object with the table and the type of
//! its own program, thrown as if by its own code.
//!
//! The object is a `std::exception`: its table, the text, and whether the text is its own to free. It is made below the
//! caller's frame, where the frame of the library's function would be.
use super::eh::{
    Dispatch,
    machine::{Cpu, Machine, RCX},
};
use std::{
    ffi::{CStr, c_char},
    ptr::null_mut,
    sync::atomic::{AtomicPtr, AtomicU64, Ordering},
};

/// `gmsvcp_exc`: places in the image; 0 = the game has no such type.
#[repr(C)]
#[derive(Clone, Copy)]
struct Kind {
    table: u32,
    info: u32,
}
/// `gmsvcp_profile`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Profile {
    image_base: u64,
    kinds: [Kind; 4],
    copy: unsafe extern "C" fn(*mut Cpu, *const c_char) -> *mut c_char,
    unsupported: unsafe extern "C" fn(*mut Cpu, *const c_char, u64),
}
static PROFILE: AtomicPtr<Profile> = AtomicPtr::new(null_mut());
static CALLS: [AtomicU64; 4] = [const { AtomicU64::new(0) }; 4];

/// `gmsvcp_fn`
type Adapter = unsafe extern "C" fn(*mut Cpu, u64);
/// In the order of the profile.
const IMPORTS: [(&CStr, Adapter); 4] = [
    (c"?_Xlength_error@std@@YAXPEBD@Z", throw::<0>),
    (c"?_Xout_of_range@std@@YAXPEBD@Z", throw::<1>),
    (c"?_Xinvalid_argument@std@@YAXPEBD@Z", throw::<2>),
    (c"?_Xbad_alloc@std@@YAXXZ", throw::<BAD_ALLOC>),
];
/// The one that brings no text.
const BAD_ALLOC: usize = 3;

/// # Safety
/// After `geh_init`, `geh_thread_init` and `gmsvcp_init`; the thread's own state, as after the return of the call, and in the
/// first argument the text.
unsafe extern "C" fn throw<const KIND: usize>(cpu: *mut Cpu, pc: u64) {
    CALLS[KIND].fetch_add(1, Ordering::Relaxed);
    // SAFETY: the caller's; a profile is never freed.
    let (profile, m) = unsafe { (&*PROFILE.load(Ordering::Acquire), Machine::new(cpu)) };
    let kind = profile.kinds[KIND];
    if kind.table == 0 || kind.info == 0 {
        // SAFETY: the host's function.
        return unsafe { (profile.unsupported)(cpu, IMPORTS[KIND].0.as_ptr(), pc) };
    }
    let frame = (m.stack() - 0x80) & !15;
    let object = frame + 0x20;
    let text = if KIND == BAD_ALLOC {
        c"bad allocation".as_ptr()
    } else {
        // SAFETY: the host's function, for a text of the game.
        unsafe { (profile.copy)(cpu, m.general(RCX) as *const c_char) }.cast_const()
    };
    m.memory.set(object, profile.image_base + u64::from(kind.table));
    m.memory.set(object + 8, text as u64);
    m.memory.set(object + 16, u64::from(KIND != BAD_ALLOC));
    // SAFETY: the caller's.
    unsafe { Dispatch::new(cpu) }.throw(object, profile.image_base + u64::from(kind.info), pc, frame)
}

/// The C functions of `guest_msvcp.h`.
mod ffi {
    use super::*;

    /// # Safety
    /// A string.
    unsafe fn find(name: *const c_char) -> Option<usize> {
        // SAFETY: the caller's.
        let name = unsafe { CStr::from_ptr(name) };
        IMPORTS.iter().position(|(n, _)| *n == name)
    }
    /// # Safety
    /// A profile whose functions do what the header says.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gmsvcp_init(profile: *const Profile) {
        // SAFETY: the caller's.
        PROFILE.store(Box::leak(Box::new(unsafe { *profile })), Ordering::Release)
    }
    /// # Safety
    /// See `find`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gmsvcp_lookup(name: *const c_char) -> Option<Adapter> {
        // SAFETY: the caller's.
        unsafe { find(name) }.map(|i| IMPORTS[i].1)
    }
    /// # Safety
    /// See `find`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gmsvcp_calls(name: *const c_char) -> u64 {
        // SAFETY: the caller's.
        unsafe { find(name) }.map_or(0, |i| CALLS[i].load(Ordering::Relaxed))
    }
}
