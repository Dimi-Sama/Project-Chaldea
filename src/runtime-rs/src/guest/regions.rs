//! What Windows says of the memory at an address (contract: `src/guest/boot/indexed_probe_win32.h`), before anything there is
//! read. Linux keeps the C++ version, over the executor's own `VirtualQuery`.
use super::{
    drawing::{READ, Span},
    memory::fgo_boot_memory_read_bytes,
};
use crate::Status;
use std::ffi::c_void;

/// `MEMORY_BASIC_INFORMATION`
#[repr(C)]
#[derive(Default)]
struct Region {
    base: u64,
    allocation: u64,
    first_protection: u32,
    partition: u32,
    bytes: u64,
    state: u32,
    protection: u32,
    kind: u32,
    zero: u32,
}
/// `SYSTEM_INFO`: of its 48 bytes, the second number is the size of a page.
#[repr(C)]
struct System([u32; 12]);
#[link(name = "kernel32")]
unsafe extern "system" {
    fn VirtualQuery(address: *const c_void, region: *mut Region, bytes: usize) -> usize;
    fn GetSystemInfo(system: *mut System);
}
const COMMITTED: u32 = 0x1000;
/// `PAGE_NOACCESS` and `PAGE_GUARD`
const CLOSED: u32 = 0x101;
/// The most regions that are asked for one after the other.
const REGIONS: u32 = 64;

impl Region {
    fn at(address: u64) -> Option<Self> {
        let mut region = Self::default();
        // SAFETY: the system writes one region; it does not read what is at the address.
        let written = unsafe { VirtualQuery(address as *const c_void, &mut region, size_of::<Self>()) };
        (written == size_of::<Self>()).then_some(region)
    }
    /// `PAGE_READONLY` to `PAGE_WRITECOPY`, and the same with `PAGE_EXECUTE_`.
    fn readable(&self) -> bool {
        self.state == COMMITTED && self.protection & CLOSED == 0 && matches!(self.protection & 0xff, 0x02 | 0x04 | 0x08 | 0x20 | 0x40 | 0x80)
    }
    fn end(&self, at: u64) -> Option<u64> {
        self.base.checked_add(self.bytes).filter(|end| self.bytes != 0 && self.base <= at && at < *end)
    }
}
/// The memory in use around an address: its range, the allocation that it is of, and its protection.
pub(super) fn committed(at: u64) -> Option<(std::ops::Range<u64>, u64, u32)> {
    let region = Region::at(at).filter(|r| r.state == COMMITTED)?;
    Some((region.base..region.end(at)?, region.allocation, region.protection))
}
/// `enough`: stops when the bytes are covered, instead of measuring all that can be read.
fn probe(at: u64, bytes: u32, enough: bool, span: &mut Span) -> Result<(), Status> {
    let mut system = System([0; 12]);
    // SAFETY: it fills the structure.
    unsafe { GetSystemInfo(&mut system) };
    *span = Span { address: at, page: system.0[1], ..Span::default() };
    if at == 0 || bytes == 0 || at.checked_add(bytes.into()).is_none() {
        return Err(Status::Invalid);
    }
    let region = Region::at(at).ok_or(Status::IoError)?;
    (span.region, span.region_bytes, span.allocation, span.protection) = (region.base, region.bytes, region.allocation, region.protection);
    span.mapped = (region.state == COMMITTED).into();
    span.readable = region.readable().into();
    let mut end = region.end(at).ok_or(Status::IoError)?;
    if span.readable == 0 {
        return Ok(());
    }
    span.readable_bytes = end - at;
    span.cut = 1;
    for _ in 1..REGIONS {
        if enough && span.readable_bytes >= bytes.into() {
            return Ok(());
        }
        let next = Region::at(end).ok_or(Status::IoError)?;
        let next_end = next.end(end).ok_or(Status::IoError)?;
        if !next.readable() {
            span.cut = 0;
            return Ok(());
        }
        end = next_end;
        span.readable_bytes = end - at;
    }
    Ok(())
}

/// The C functions of the header.
///
/// # Safety
/// As it says: `out` is null or room for the answer; for a read, the memory stays as it is meanwhile.
mod ffi {
    use super::*;

    unsafe fn ask(at: u64, bytes: u32, out: *mut Span, enough: bool) -> Status {
        // SAFETY: see the module.
        unsafe { out.as_mut() }.ok_or(Status::Invalid).and_then(|out| probe(at, bytes, enough, out)).into()
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_indexed_probe_win32(_: *mut c_void, at: u64, bytes: u32, out: *mut Span) -> Status {
        // SAFETY: see the module.
        unsafe { ask(at, bytes, out, false) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_indexed_probe_span_win32(_: *mut c_void, at: u64, bytes: u32, out: *mut Span) -> Status {
        // SAFETY: see the module.
        unsafe { ask(at, bytes, out, true) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_indexed_read_win32(_: *mut c_void, at: u64, out: *mut u8, bytes: u32) -> Status {
        if out.is_null() || !(1..=READ as u32).contains(&bytes) {
            return Status::Invalid;
        }
        let mut span = Span::default();
        if let Err(status) = probe(at, bytes, true, &mut span) {
            return status;
        }
        if span.readable_bytes < bytes.into() {
            return Status::Unavailable;
        }
        // SAFETY: the system says that these can be read; see the module.
        unsafe { fgo_boot_memory_read_bytes(at as *const u8, out, bytes) }
    }
}
