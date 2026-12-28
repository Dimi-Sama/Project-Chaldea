//! The game's files as its own C library's records (contract: `src/guest/boot/file_bridge.h`): `_stat64`, `__finddata64_t`,
//! and numbers for its searches. A value that does not fit fails and nothing is written; nothing is cut.
use super::{
    FileInfo, Files, Find, Outcome,
    errno::*,
    ffi::{CEntry, answer, fgo_boot_files_find_close, fgo_boot_files_find_first, fgo_boot_files_find_next, fgo_boot_files_stat},
    sys,
};
use std::{
    cell::{Cell, RefCell},
    ffi::{c_char, c_int},
    mem::MaybeUninit,
};

pub(crate) const STAT_BYTES: usize = 56;
pub(crate) const FIND_BYTES: usize = 304;
const NAME: usize = 40;
const NO_SEARCH: u64 = u64::MAX;
const MOST: u64 = i64::MAX as u64;

/// Little endian, at its place.
fn put<const N: usize>(to: &mut [u8], at: usize, bytes: [u8; N]) {
    to[at..at + N].copy_from_slice(&bytes);
}
fn stat_record(s: &FileInfo) -> Outcome<[u8; STAT_BYTES]> {
    let unsigned = |v: u32| u16::try_from(v).map_err(|_| EOVERFLOW);
    let signed = |v: i32| i16::try_from(v).map_err(|_| EOVERFLOW);
    if s.bytes > MOST {
        return Err(EOVERFLOW);
    }
    let mut r = [0; STAT_BYTES];
    put(&mut r, 0, s.device.to_le_bytes());
    put(&mut r, 4, unsigned(s.inode)?.to_le_bytes());
    put(&mut r, 6, unsigned(s.mode)?.to_le_bytes());
    put(&mut r, 8, signed(s.links)?.to_le_bytes());
    put(&mut r, 10, signed(s.user)?.to_le_bytes());
    put(&mut r, 12, signed(s.group)?.to_le_bytes());
    put(&mut r, 16, s.remote_device.to_le_bytes());
    put(&mut r, 24, s.bytes.to_le_bytes());
    put(&mut r, 32, s.accessed.to_le_bytes());
    put(&mut r, 40, s.modified.to_le_bytes());
    put(&mut r, 48, s.created.to_le_bytes());
    Ok(r)
}
fn find_record(e: &CEntry) -> Outcome<[u8; FIND_BYTES]> {
    if e.bytes > MOST {
        return Err(EOVERFLOW);
    }
    let length = e.name.iter().position(|c| *c == 0).ok_or(EINVAL)?;
    if length >= FIND_BYTES - NAME - 4 {
        return Err(ENAMETOOLONG);
    }
    let name = &e.name[..length];
    if !name.is_ascii() {
        return Err(EILSEQ);
    }
    let mut r = [0; FIND_BYTES];
    put(&mut r, 0, e.attributes.to_le_bytes());
    put(&mut r, 8, e.created.to_le_bytes());
    put(&mut r, 16, e.accessed.to_le_bytes());
    put(&mut r, 24, e.modified.to_le_bytes());
    put(&mut r, 32, e.bytes.to_le_bytes());
    r[NAME..NAME + length].copy_from_slice(name);
    Ok(r)
}
/// `fgo_boot_file_bridge`: the searches that are open, under numbers that are never given twice.
pub struct Bridge {
    files: *mut Files,
    searches: RefCell<Vec<(u64, *mut Find)>>,
    next: Cell<u64>,
}
/// What one of the functions of `ffi` left in `errno`, when it says that it failed.
fn passed(result: c_int) -> Outcome<()> {
    if result == 0 { Ok(()) } else { Err(sys::errno()) }
}
impl Bridge {
    fn at(&self, id: u64) -> Outcome<usize> {
        self.searches.borrow().iter().position(|s| s.0 == id).ok_or(EBADF)
    }
    fn close(&self, at: usize) -> Outcome<()> {
        let (_, find) = self.searches.borrow_mut().remove(at);
        // SAFETY: from `fgo_boot_files_find_first`, and out of the list: this is the last time.
        passed(unsafe { fgo_boot_files_find_close(find) })
    }
}

/// # Safety
/// Null, or room for `room` bytes.
unsafe fn place<const N: usize>(out: *mut [u8; N], room: u64) -> Outcome<*mut [u8; N]> {
    if out.is_null() || room < N as u64 { Err(EINVAL) } else { Ok(out) }
}
/// # Safety
/// Null or a bridge.
unsafe fn known<'a>(b: *const Bridge) -> Outcome<&'a Bridge> {
    // SAFETY: the caller's.
    unsafe { b.as_ref() }.ok_or(EINVAL)
}
/// # Safety
/// Every function here: pointers are null or valid for what they are and the room beside them, the files outlive their
/// bridge, and a bridge is null or from `fgo_boot_file_bridge_create` and not yet destroyed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_stat64_write(s: *const FileInfo, out: *mut [u8; STAT_BYTES], room: u64) -> c_int {
    // SAFETY: the caller's promise.
    answer(unsafe {
        (|| {
            let (s, out) = (s.as_ref().ok_or(EINVAL)?, place(out, room)?);
            out.write(stat_record(s)?);
            Ok(())
        })()
    })
}
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_find64_write(e: *const CEntry, out: *mut [u8; FIND_BYTES], room: u64) -> c_int {
    // SAFETY: the caller's promise.
    answer(unsafe {
        (|| {
            let (e, out) = (e.as_ref().ok_or(EINVAL)?, place(out, room)?);
            out.write(find_record(e)?);
            Ok(())
        })()
    })
}
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_stat64(files: *mut Files, guest: *const c_char, out: *mut [u8; STAT_BYTES], room: u64) -> c_int {
    // SAFETY: the caller's promise.
    answer(unsafe {
        (|| {
            let (out, mut s) = (place(out, room)?, FileInfo::default());
            passed(fgo_boot_files_stat(files, guest, &mut s))?;
            out.write(stat_record(&s)?);
            Ok(())
        })()
    })
}
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_bridge_create(files: *mut Files, out: *mut *mut Bridge) -> c_int {
    if files.is_null() || out.is_null() {
        return answer(Err(EINVAL));
    }
    // SAFETY: the caller's promise.
    unsafe { out.write(Box::into_raw(Box::new(Bridge { files, searches: RefCell::default(), next: Cell::new(1) }))) }
    0
}
/// The number of a search, or `NO_SEARCH`.
///
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_find_first(b: *const Bridge, pattern: *const c_char, out: *mut [u8; FIND_BYTES], room: u64) -> u64 {
    // SAFETY: the caller's promise; an entry is there when a search is.
    let found: Outcome<u64> = unsafe {
        (|| {
            let (b, out, mut entry) = (known(b)?, place(out, room)?, MaybeUninit::uninit());
            let id = b.next.get();
            if id > MOST {
                return Err(EOVERFLOW);
            }
            let find = fgo_boot_files_find_first(b.files, pattern, entry.as_mut_ptr());
            if find.is_null() {
                return Err(sys::errno());
            }
            let record = find_record(entry.assume_init_ref()).inspect_err(|_| _ = fgo_boot_files_find_close(find))?;
            out.write(record);
            b.next.set(id + 1);
            b.searches.borrow_mut().push((id, find));
            Ok(id)
        })()
    };
    found.unwrap_or_else(|e| {
        sys::set_errno(e);
        NO_SEARCH
    })
}
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_find_next(b: *const Bridge, id: u64, out: *mut [u8; FIND_BYTES], room: u64) -> c_int {
    // SAFETY: the caller's promise; an entry is there when the answer is 0.
    answer(unsafe {
        (|| {
            let b = known(b).map_err(|_| EBADF)?;
            let find = b.searches.borrow()[b.at(id)?].1;
            let (out, mut entry) = (place(out, room)?, MaybeUninit::uninit());
            passed(fgo_boot_files_find_next(find, entry.as_mut_ptr()))?;
            out.write(find_record(entry.assume_init_ref())?);
            Ok(())
        })()
    })
}
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_find_close(b: *const Bridge, id: u64) -> c_int {
    // SAFETY: the caller's promise.
    answer(unsafe { known(b) }.map_err(|_| EBADF).and_then(|b| b.close(b.at(id)?)))
}
/// Closes every search. When one of them could not be closed the bridge stays, empty, for another call.
///
/// # Safety
/// See `fgo_boot_file_stat64_write`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_boot_file_bridge_destroy(b: *mut Bridge) -> c_int {
    let mut result = Ok(());
    // SAFETY: the caller's promise.
    let Some(bridge) = (unsafe { b.as_ref() }) else { return answer(Err(EINVAL)) };
    let open = bridge.searches.borrow().len();
    for last in (0..open).rev() {
        if let Err(e) = bridge.close(last) {
            result = Err(e);
        }
    }
    if result.is_ok() {
        // SAFETY: the caller's promise, for the last time.
        drop(unsafe { Box::from_raw(b) });
    }
    answer(result)
}
