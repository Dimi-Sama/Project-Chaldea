//! The host below `boot_files` on Windows: the C library the game's own streams come from, and a few system calls.
use super::{Entry, FileInfo, LIMIT, Mode, Outcome, Use, errno::*, names};
use crate::host::{os, own_games, wide};
use std::{
    ffi::{c_int, c_long, c_void},
    io,
    ptr::NonNull,
};

type Wide = *const u16;
/// `struct _stat64`
#[repr(C)]
#[derive(Default)]
struct Stat {
    device: u32,
    inode: u16,
    mode: u16,
    links: i16,
    user: i16,
    group: i16,
    remote_device: u32,
    bytes: i64,
    accessed: i64,
    modified: i64,
    created: i64,
}
/// `struct _wfinddata64_t`
#[repr(C)]
struct Found {
    attributes: u32,
    created: i64,
    accessed: i64,
    modified: i64,
    bytes: i64,
    name: [u16; 260],
}
unsafe extern "C" {
    fn _errno() -> *mut c_int;
    fn _wfopen(path: Wide, mode: Wide) -> *mut c_void;
    fn _wsopen_s(descriptor: *mut c_int, path: Wide, flags: c_int, share: c_int, permissions: c_int) -> c_int;
    fn _close(descriptor: c_int) -> c_int;
    fn _wstat64(path: Wide, out: *mut Stat) -> c_int;
    fn _wmkdir(path: Wide) -> c_int;
    fn _wrmdir(path: Wide) -> c_int;
    fn _wremove(path: Wide) -> c_int;
    fn _wrename(from: Wide, to: Wide) -> c_int;
    fn _wfindfirst64(pattern: Wide, out: *mut Found) -> isize;
    fn _wfindnext64(handle: isize, out: *mut Found) -> c_int;
    fn _findclose(handle: isize) -> c_int;
    pub fn _fseeki64(file: *mut c_void, offset: i64, origin: c_int) -> c_int;
    pub fn _ftelli64(file: *mut c_void) -> i64;
}
#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetFileAttributesW(path: Wide) -> u32;
    fn CopyFileW(from: Wide, to: Wide, keep: c_int) -> c_int;
    fn MoveFileExW(from: Wide, to: Wide, flags: u32) -> c_int;
}
const _: () = assert!(size_of::<Stat>() == 56 && size_of::<Found>() == 560 && size_of::<c_long>() == 4);
pub use {_fseeki64 as seek, _ftelli64 as tell};

const READ_WRITE: c_int = 0x180;
const SHARE_ALL: c_int = 0x40;
const DIRECTORY: u32 = 0x10;
const REPARSE_POINT: u32 = 0x400;

pub fn errno() -> i32 {
    // SAFETY: the C library's own variable of this thread.
    unsafe { *_errno() }
}
pub fn set_errno(value: i32) {
    // SAFETY: as above.
    unsafe { *_errno() = value }
}
fn text(path: &[u8]) -> Outcome<Vec<u16>> {
    wide(path).map_err(|_| EINVAL)
}
fn done(result: c_int) -> Outcome<()> {
    if result == 0 { Ok(()) } else { Err(errno()) }
}
fn attributes(path: &[u8]) -> Outcome<io::Result<u32>> {
    let path = text(path)?;
    // SAFETY: a text with its NUL.
    let found = unsafe { GetFileAttributesW(path.as_ptr()) };
    Ok(if found == u32::MAX { Err(io::Error::last_os_error()) } else { Ok(found) })
}
fn of_system(error: &io::Error) -> i32 {
    match error.raw_os_error() {
        Some(2 | 3) => ENOENT,
        Some(80 | 183) => EEXIST,
        Some(112) => ENOSPC,
        Some(8) => ENOMEM,
        _ => EACCES,
    }
}

/// Every component from the drive on: there, no link, and a folder before the last one. `absent`: the last may be missing.
fn guard(path: &[u8], absent: bool) -> Outcome<()> {
    let last = path.len();
    for end in (3..=last).filter(|&i| i == last || path[i] == b'\\') {
        match attributes(&path[..end])? {
            Err(e) if absent && end == last && matches!(e.raw_os_error(), Some(2 | 3)) => return Ok(()),
            Err(e) => return Err(if e.raw_os_error() == Some(5) { EACCES } else { ENOENT }),
            Ok(a) if a & REPARSE_POINT != 0 => return Err(EACCES),
            Ok(a) if end < last && a & DIRECTORY == 0 => return Err(ENOTDIR),
            Ok(_) => {}
        }
    }
    Ok(())
}
/// An absolute path with a drive, '\\' between the names and none at the end.
pub fn alias(path: &[u8]) -> Outcome<Vec<u8>> {
    if path.len() >= LIMIT {
        return Err(EINVAL);
    }
    let given = os(path).map_err(|_| EINVAL)?;
    if !matches!(path, [_, b':', b'/' | b'\\', rest @ ..] if !rest.contains(&b':')) {
        return Err(EACCES);
    }
    let full = std::path::absolute(given).map_err(|_| ENAMETOOLONG)?;
    let mut out = full.into_os_string().into_string().map_err(|_| EINVAL)?.into_bytes();
    while out.len() > 3 && out.ends_with(b"\\") {
        out.pop();
    }
    if out.len() < LIMIT { Ok(out) } else { Err(ENAMETOOLONG) }
}
pub fn root(path: &[u8], of: Use) -> Outcome<Vec<u8>> {
    let out = alias(path)?;
    guard(&out, false)?;
    if of != Use::Pack {
        names::normal(&path[2..], names::Place::Root)?;
    }
    if !attributes(&out)?.is_ok_and(|a| a & DIRECTORY != 0) {
        return Err(ENOTDIR);
    }
    /* the developer's own game folder: nothing is written there, and its reference copy is not even read */
    let kept = own_games(if of == Use::Written { "" } else { "/fgo-arcade/reference" });
    if kept.is_some_and(|kept| within(&out, kept.as_bytes())) { Err(EACCES) } else { Ok(out) }
}
pub fn within(path: &[u8], root: &[u8]) -> bool {
    names::below(path, root).is_some()
}
/// The host's path for a checked name below a root.
pub fn place(root: &[u8], relative: &[u8], absent: bool) -> Outcome<Vec<u8>> {
    if root.len() + relative.len() + 2 >= LIMIT {
        return Err(ENAMETOOLONG);
    }
    let mut out = root.to_vec();
    if !relative.is_empty() {
        out.push(b'\\');
        out.extend(relative.iter().map(|&c| if c == b'/' { b'\\' } else { c }));
    }
    guard(&out, absent).map(|()| out)
}
pub fn exists(path: &[u8]) -> bool {
    attributes(path).is_ok_and(|a| a.is_ok())
}
pub fn is_file(path: &[u8]) -> bool {
    attributes(path).is_ok_and(|a| a.is_ok_and(|a| a & DIRECTORY == 0))
}
pub fn copy_new(from: &[u8], to: &[u8]) -> Outcome<()> {
    let (from, to) = (text(from)?, text(to)?);
    // SAFETY: two texts with their NUL.
    if unsafe { CopyFileW(from.as_ptr(), to.as_ptr(), 1) } == 0 { Err(of_system(&io::Error::last_os_error())) } else { Ok(()) }
}

pub fn open_stream(path: &[u8], mode: &Mode) -> Outcome<NonNull<c_void>> {
    let path = text(path)?;
    let letters = [Some(mode.kind), mode.update.then_some(b'+'), mode.translation];
    let mode: Vec<u16> = letters.into_iter().flatten().map(u16::from).chain([0]).collect();
    // SAFETY: two texts with their NUL.
    NonNull::new(unsafe { _wfopen(path.as_ptr(), mode.as_ptr()) }).ok_or_else(errno)
}
fn open(path: &[u8], flags: c_int) -> Outcome<c_int> {
    let (path, mut descriptor) = (text(path)?, -1);
    // SAFETY: a text with its NUL and one result.
    match unsafe { _wsopen_s(&mut descriptor, path.as_ptr(), flags, SHARE_ALL, READ_WRITE) } {
        0 if descriptor >= 0 => Ok(descriptor),
        0 => Err(EIO),
        error => Err(error),
    }
}
const WRITE_ONLY: c_int = 1;
const BOTH: c_int = 2;
const APPEND: c_int = 8;
const NOT_INHERITED: c_int = 0x80;
const CREATE: c_int = 0x100;
const TRUNCATE: c_int = 0x200;
const BINARY: c_int = 0x8000;
pub fn open_descriptor(path: &[u8], mode: &Mode) -> Outcome<c_int> {
    let access = if mode.update { BOTH } else { WRITE_ONLY };
    let how = match mode.kind {
        b'r' if !mode.update => 0,
        b'r' => BOTH,
        b'w' => access | CREATE | TRUNCATE,
        _ => access | CREATE | APPEND,
    };
    open(path, how | BINARY | NOT_INHERITED)
}
/// The game's one direct `_sopen_s`, in the C library's own text mode.
pub fn open_marker(path: &[u8]) -> Outcome<c_int> {
    open(path, super::MARKER_FLAGS)
}
pub fn close_descriptor(descriptor: c_int) -> Outcome<()> {
    // SAFETY: called once for a descriptor of `open`.
    done(unsafe { _close(descriptor) })
}

pub fn info(path: &[u8]) -> Outcome<FileInfo> {
    let (path, mut s) = (text(path)?, Stat::default());
    // SAFETY: a text with its NUL and one result.
    done(unsafe { _wstat64(path.as_ptr(), &mut s) })?;
    Ok(FileInfo {
        bytes: s.bytes as u64,
        accessed: s.accessed,
        modified: s.modified,
        created: s.created,
        device: s.device,
        remote_device: s.remote_device,
        inode: s.inode.into(),
        mode: s.mode.into(),
        links: s.links.into(),
        user: s.user.into(),
        group: s.group.into(),
        zero: 0,
    })
}
/// Again for a tenth of a second while a plain file is refused: a scanner that has just seen it written holds it for a few
/// milliseconds, and the game saves its settings by moving a new file over the old one.
fn patiently<E: Copy>(file: &[u8], held: fn(E) -> bool, mut act: impl FnMut() -> Result<(), E>) -> Result<(), E> {
    for _ in 0..10 {
        match act() {
            Err(e) if held(e) && is_file(file) => std::thread::sleep(std::time::Duration::from_millis(10)),
            done => return done,
        }
    }
    act()
}
pub fn make_directory(path: &[u8]) -> Outcome<()> {
    let path = text(path)?;
    // SAFETY: a text with its NUL, here and below.
    done(unsafe { _wmkdir(path.as_ptr()) })
}
pub fn remove_directory(path: &[u8]) -> Outcome<()> {
    let path = text(path)?;
    done(unsafe { _wrmdir(path.as_ptr()) })
}
pub fn remove(path: &[u8]) -> Outcome<()> {
    let name = text(path)?;
    patiently(path, |e| e == EACCES, || done(unsafe { _wremove(name.as_ptr()) }))
}
pub fn rename(from: &[u8], to: &[u8]) -> Outcome<()> {
    let (old, new) = (text(from)?, text(to)?);
    patiently(from, |e| e == EACCES, || done(unsafe { _wrename(old.as_ptr(), new.as_ptr()) }))
}
pub fn move_file(from: &[u8], to: &[u8], flags: u32) -> Result<(), u32> {
    let (Ok(old), Ok(new)) = (text(from), text(to)) else { return Err(super::INVALID_PARAMETER) };
    let act = || {
        // SAFETY: two texts with their NUL.
        if unsafe { MoveFileExW(old.as_ptr(), new.as_ptr(), flags) } == 0 { Err(io::Error::last_os_error().raw_os_error().unwrap_or(0) as u32) } else { Ok(()) }
    };
    /* nothing ever replaces a folder: no reason to wait */
    if exists(to) && !is_file(to) { act() } else { patiently(from, |e| matches!(e, 5 | 32), act) }
}

/// One `_wfindfirst64` search.
pub struct Listing {
    handle: isize,
    found: Found,
    fresh: bool,
}
impl Listing {
    pub fn open(directory: &[u8], mask: &[u8]) -> Outcome<Self> {
        if directory.len() + mask.len() + 2 >= LIMIT {
            return Err(ENAMETOOLONG);
        }
        let pattern = text(&[directory, b"\\", mask].concat())?;
        let mut found = Found { attributes: 0, created: 0, accessed: 0, modified: 0, bytes: 0, name: [0; 260] };
        // SAFETY: a text with its NUL and one result.
        match unsafe { _wfindfirst64(pattern.as_ptr(), &mut found) } {
            -1 => Err(errno()),
            handle => Ok(Self { handle, found, fresh: true }),
        }
    }
    pub fn next(&mut self) -> Outcome<Entry> {
        if !std::mem::take(&mut self.fresh) {
            // SAFETY: an open search and its result.
            done(unsafe { _wfindnext64(self.handle, &mut self.found) })?;
        }
        let f = &self.found;
        let name = &f.name[..f.name.iter().position(|&c| c == 0).unwrap_or(f.name.len())];
        let name = String::from_utf16(name).map_err(|_| EILSEQ)?.into_bytes();
        Ok(Entry { name, bytes: f.bytes as u64, attributes: f.attributes, created: f.created, accessed: f.accessed, modified: f.modified })
    }
    /// What the search says is the file's; a link was refused before.
    pub fn complete(&self, _: &[u8], entry: Entry) -> Option<Entry> {
        Some(entry)
    }
    pub fn close(self) -> Outcome<()> {
        // SAFETY: an open search, given up here.
        done(unsafe { _findclose(self.handle) })
    }
}
