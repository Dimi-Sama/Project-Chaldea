//! Atomic operations on the game's memory (contract: `src/guest/boot/atomic_memory.h`).
//!
//! The game is x86-64 code and so is this computer: each operation is the processor's own instruction on the game's bytes,
//! as in the translated code, so the two agree without a lock of ours. The game chooses the address, at any alignment. The
//! processor allows that and Rust's atomic types do not, hence the assembly.
use crate::{Status, blob::Result};
use std::{
    arch::{asm, x86_64::*},
    sync::atomic::{AtomicU64, Ordering, fence},
};

const AND: u32 = 1;
const OR: u32 = 2;
const XOR: u32 = 3;
/// How often a 16-byte operation was asked for: there is none.
static UNSUPPORTED_128: AtomicU64 = AtomicU64::new(0);

/// The size of an operand.
#[derive(Clone, Copy)]
enum Width {
    One,
    Two,
    Four,
    Eight,
}
impl Width {
    fn exact(bytes: u32) -> Option<Self> {
        Some(match bytes {
            1 => Self::One,
            2 => Self::Two,
            4 => Self::Four,
            8 => Self::Eight,
            _ => return None,
        })
    }
    fn asked(bytes: u32) -> Result<Self> {
        if bytes == 16 {
            UNSUPPORTED_128.fetch_add(1, Ordering::Relaxed);
            return Err(Status::Unavailable);
        }
        Self::exact(bytes).ok_or(Status::Invalid)
    }
    fn narrow(self, value: u64) -> u64 {
        match self {
            Self::One => value & 0xff,
            Self::Two => value & 0xffff,
            Self::Four => value & 0xffff_ffff,
            Self::Eight => value,
        }
    }
}

/// One instruction in its four sizes. `v` is what it takes and what it leaves.
macro_rules! sized {
    ($width:expr, $p:expr, $v:ident, $op:literal) => {
        match $width {
            Width::One => { let mut b = $v as u8; asm!(concat!($op, " byte ptr [{p}], {v}"), p = in(reg) $p, v = inout(reg_byte) b, options(nostack)); $v = b.into(); }
            Width::Two => { let mut b = $v as u16; asm!(concat!($op, " word ptr [{p}], {v:x}"), p = in(reg) $p, v = inout(reg) b, options(nostack)); $v = b.into(); }
            Width::Four => { let mut b = $v as u32; asm!(concat!($op, " dword ptr [{p}], {v:e}"), p = in(reg) $p, v = inout(reg) b, options(nostack)); $v = b.into(); }
            Width::Eight => asm!(concat!($op, " qword ptr [{p}], {v}"), p = in(reg) $p, v = inout(reg) $v, options(nostack)),
        }
    };
}
/// # Safety
/// Here and below: `p` has the width's bytes, readable, and writable except for `load`. Others may use them meanwhile.
unsafe fn load(p: *const u8, width: Width) -> u64 {
    let value: u64;
    // SAFETY: the caller's.
    unsafe {
        match width {
            Width::One => asm!("movzx {v:e}, byte ptr [{p}]", p = in(reg) p, v = out(reg) value, options(nostack, readonly, preserves_flags)),
            Width::Two => asm!("movzx {v:e}, word ptr [{p}]", p = in(reg) p, v = out(reg) value, options(nostack, readonly, preserves_flags)),
            Width::Four => asm!("mov {v:e}, dword ptr [{p}]", p = in(reg) p, v = out(reg) value, options(nostack, readonly, preserves_flags)),
            Width::Eight => asm!("mov {v}, qword ptr [{p}]", p = in(reg) p, v = out(reg) value, options(nostack, readonly, preserves_flags)),
        }
    }
    value
}
/// Gives what was there.
unsafe fn exchange(p: *mut u8, width: Width, mut value: u64) -> u64 {
    // SAFETY: the caller's.
    unsafe { sized!(width, p, value, "xchg") }
    value
}
/// Gives what was there.
unsafe fn add(p: *mut u8, width: Width, mut value: u64) -> u64 {
    // SAFETY: the caller's.
    unsafe { sized!(width, p, value, "lock xadd") }
    value
}
/// Gives what was there: `expected` when `desired` took its place.
unsafe fn compare_exchange(p: *mut u8, width: Width, expected: u64, desired: u64) -> u64 {
    let mut seen = expected;
    // SAFETY: the caller's.
    unsafe {
        match width {
            Width::One => asm!("lock cmpxchg byte ptr [{p}], {d}", p = in(reg) p, d = in(reg_byte) desired as u8, inout("rax") seen, options(nostack)),
            Width::Two => asm!("lock cmpxchg word ptr [{p}], {d:x}", p = in(reg) p, d = in(reg) desired, inout("rax") seen, options(nostack)),
            Width::Four => asm!("lock cmpxchg dword ptr [{p}], {d:e}", p = in(reg) p, d = in(reg) desired, inout("rax") seen, options(nostack)),
            Width::Eight => asm!("lock cmpxchg qword ptr [{p}], {d}", p = in(reg) p, d = in(reg) desired, inout("rax") seen, options(nostack)),
        }
    }
    width.narrow(seen)
}
/// Gives what was there.
unsafe fn logic(p: *mut u8, width: Width, change: impl Fn(u64) -> u64) -> u64 {
    // SAFETY: the caller's.
    unsafe {
        let mut old = load(p, width);
        loop {
            match compare_exchange(p, width, old, change(old)) {
                seen if seen == old => return old,
                seen => old = seen,
            }
        }
    }
}
/// The bytes there do not go around the end of the memory.
fn spans(p: *const u8, bytes: u32) -> bool {
    !p.is_null() && bytes != 0 && p.addr() <= usize::MAX - bytes as usize
}
/// `other` is the caller's own, beside the game's bytes.
fn beside<T>(p: *const u8, bytes: u32, other: *const T, size: u32) -> Result<()> {
    let (a, b) = (p.addr(), other.addr());
    let good = spans(p, bytes) && spans(other.cast(), size) && (a + bytes as usize <= b || b + size as usize <= a);
    if good { Ok(()) } else { Err(Status::Invalid) }
}

/// # Safety
/// Every function here: the address has `width` bytes of the game's memory for as long as the call, and what is written to
/// or read from beside it is null or the caller's own.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_load(p: *const u8, width: u32, value: *mut u64) -> Status {
    let checked = Width::asked(width).and_then(|w| beside(p, width, value, 8).map(|()| w));
    // SAFETY: the caller's promise.
    checked.map(|w| unsafe { value.write(load(p, w)) }).into()
}
/// Seen by everyone before this thread's next read.
///
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_store(p: *mut u8, width: u32, value: u64) -> Status {
    let checked = Width::asked(width).and_then(|w| if spans(p, width) { Ok(w) } else { Err(Status::Invalid) });
    // SAFETY: the caller's promise.
    checked.map(|w| unsafe { _ = exchange(p, w, value) }).into()
}
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_exchange(p: *mut u8, width: u32, value: u64, observed: *mut u64) -> Status {
    let checked = Width::asked(width).and_then(|w| beside(p, width, observed, 8).map(|()| w));
    // SAFETY: the caller's promise.
    checked.map(|w| unsafe { observed.write(exchange(p, w, value)) }).into()
}
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_compare_exchange(
    p: *mut u8,
    width: u32,
    expected: u64,
    desired: u64,
    observed: *mut u64,
    exchanged: *mut u32,
) -> Status {
    let checked = || {
        let w = Width::asked(width)?;
        beside(p, width, observed, 8)?;
        beside(p, width, exchanged, 4)?;
        Ok(w)
    };
    let done = checked().map(|w| {
        let expected = w.narrow(expected);
        // SAFETY: the caller's promise.
        unsafe {
            let seen = compare_exchange(p, w, expected, desired);
            observed.write(seen);
            exchanged.write((seen == expected).into());
        }
    });
    done.into()
}
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_fetch_add(p: *mut u8, width: u32, value: u64, observed: *mut u64) -> Status {
    let checked = Width::asked(width).and_then(|w| beside(p, width, observed, 8).map(|()| w));
    // SAFETY: the caller's promise.
    checked.map(|w| unsafe { observed.write(add(p, w, value)) }).into()
}
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_fetch_logic(p: *mut u8, width: u32, operation: u32, value: u64, observed: *mut u64) -> Status {
    let checked = Width::asked(width).and_then(|w| beside(p, width, observed, 8).map(|()| w));
    let done = checked.and_then(|w| {
        // SAFETY: the caller's promise.
        let old = unsafe {
            match operation {
                AND => logic(p, w, |old| old & value),
                OR => logic(p, w, |old| old | value),
                XOR => logic(p, w, |old| old ^ value),
                _ => return Err(Status::Invalid),
            }
        };
        // SAFETY: the caller's promise.
        unsafe { observed.write(old) }
        Ok(())
    });
    done.into()
}
/// At most 16 bytes: 1, 2, 4, 8 and 16 in one read, any other number as it comes.
///
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_read_bytes(p: *const u8, out: *mut u8, bytes: u32) -> Status {
    if bytes > 16 || beside(p, bytes, out, bytes).is_err() {
        return Status::Invalid;
    }
    // SAFETY: the caller's promise; `out` is beside the game's bytes, with as much room.
    unsafe {
        match (Width::exact(bytes), bytes) {
            (Some(w), _) => out.copy_from_nonoverlapping(load(p, w).to_le_bytes().as_ptr(), bytes as usize),
            (_, 16) => _mm_storeu_si128(out.cast(), _mm_loadu_si128(p.cast())),
            _ => (0..bytes as usize).for_each(|i| out.add(i).write(load(p.add(i), Width::One) as u8)),
        }
    }
    Status::Ok
}
/// As `fgo_boot_memory_read_bytes`; seen by everyone before this thread's next read.
///
/// # Safety
/// See `fgo_boot_memory_load`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_memory_write_bytes(p: *mut u8, from: *const u8, bytes: u32) -> Status {
    if bytes > 16 || beside(p, bytes, from, bytes).is_err() {
        return Status::Invalid;
    }
    // SAFETY: as above, the other way.
    unsafe {
        match (Width::exact(bytes), bytes) {
            (Some(w), _) => {
                let mut value = [0; 8];
                from.copy_to_nonoverlapping(value.as_mut_ptr(), bytes as usize);
                exchange(p, w, u64::from_le_bytes(value));
            }
            (_, 16) => _mm_storeu_si128(p.cast(), _mm_loadu_si128(from.cast())),
            _ => (0..bytes as usize).for_each(|i| p.add(i).write_volatile(from.add(i).read())),
        }
    }
    fence(Ordering::SeqCst);
    Status::Ok
}
/// Counted, and never done.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_boot_memory_compare_exchange128(_: *mut u8, _: *const u64, _: *const u64, _: *mut u64, _: *mut u32) -> Status {
    UNSUPPORTED_128.fetch_add(1, Ordering::Relaxed);
    Status::Unavailable
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_boot_memory_unsupported128_count() -> u64 {
    UNSUPPORTED_128.load(Ordering::Relaxed)
}
