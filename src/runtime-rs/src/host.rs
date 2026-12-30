//! Host files (contract: `src/runtime/host.h`): canonical roots, no links followed inside them, atomic flushed replacement
//! of a save, and the last failure of each thread for the diagnostics.
//!
//! A path is bytes without a NUL: UTF-8 with '/' on Windows, anything on Linux.
use crate::{Status, blob::Result};
use std::{
    cell::RefCell,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    path::PathBuf,
    sync::atomic::{AtomicU64, Ordering::Relaxed},
};

pub const PATH_BYTES: usize = 4096;
pub const FILE_LIMIT: u64 = 16 * 1024 * 1024;

/// The developer's own game directory, or what is `below` it ("/part/part"): `src/runtime/own_games.h`. None in a build that was
/// not given one, as those for players are not.
#[cfg(windows)]
pub fn own_games(below: &str) -> Option<String> {
    option_env!("FGO_OWN_GAMES").filter(|root| !root.is_empty()).map(|root| format!("{root}{below}").replace('/', "\\"))
}

/// `fgo_host_io_error`: paths and numbers only, never the contents of a save.
#[repr(C)]
#[derive(Clone)]
pub struct IoError {
    status: u32,
    native_error: u32,
    exists: u32,
    readable: u32,
    writable: u32,
    operation: [u8; 32],
    path: [u8; PATH_BYTES],
}
impl IoError {
    /// The last failure, when it is the one that gave this status.
    pub(crate) fn describe(&self, status: Status) -> Option<String> {
        let text = |bytes: &[u8]| String::from_utf8_lossy(bytes.split(|&b| b == 0).next().unwrap_or_default()).into_owned();
        (self.status == status as u32 && self.operation[0] != 0).then(|| {
            format!(
                "status={} operation={} native_error={} exists={} readable={} writable={} path=\"{}\"",
                self.status,
                text(&self.operation),
                self.native_error,
                self.exists,
                self.readable,
                self.writable,
                text(&self.path)
            )
        })
    }
    const NONE: Self = Self { status: 0, native_error: 0, exists: 0, readable: 0, writable: 0, operation: [0; 32], path: [0; PATH_BYTES] };
}
thread_local! {
    static LAST: RefCell<IoError> = const { RefCell::new(IoError::NONE) };
}
fn clear() {
    LAST.with_borrow_mut(|e| *e = IoError::NONE);
}
/// Notes a failure and returns its status.
pub fn failure(operation: &str, path: &[u8], status: Status, native: i32) -> Status {
    record(operation.as_bytes(), Some(path), status as u32, native as u32);
    status
}
fn failed(operation: &str, path: &[u8], error: &io::Error) -> Status {
    failure(operation, path, Status::IoError, error.raw_os_error().unwrap_or(0))
}
fn record(operation: &[u8], path: Option<&[u8]>, status: u32, native_error: u32) {
    let (exists, readable, writable) = path.map_or((false, false, false), sys::rights);
    LAST.with_borrow_mut(|e| {
        *e = IoError { status, native_error, exists: exists.into(), readable: readable.into(), writable: writable.into(), ..IoError::NONE };
        for (to, from) in e.operation[..31].iter_mut().zip(operation) {
            *to = *from;
        }
        /* control characters in a path must not add lines to a log */
        for (to, from) in e.path[..PATH_BYTES - 1].iter_mut().zip(path.unwrap_or_default()) {
            *to = if *from < 32 || matches!(from, 127 | b'"') { b'?' } else { *from };
        }
    });
}

/// An image waits for this thread: on a busy computer it goes before the ordinary threads of other programs. Linux gives no
/// program that right by default. FGO_THREAD_PRIORITY=0 leaves it to the system, as for the game's own thread.
pub fn ahead_of_others(thread: &std::thread::JoinHandle<()>) {
    #[cfg(windows)]
    if std::env::var_os("FGO_THREAD_PRIORITY").is_none_or(|v| v != "0") {
        use std::os::windows::io::AsRawHandle;
        #[link(name = "kernel32")]
        unsafe extern "system" {
            fn SetThreadPriority(thread: *mut std::ffi::c_void, priority: i32) -> i32;
        }
        const ABOVE_NORMAL: i32 = 1;
        // SAFETY: a thread this program holds. Refused, it stays as it was.
        unsafe { SetThreadPriority(thread.as_raw_handle(), ABOVE_NORMAL) };
    }
    #[cfg(not(windows))]
    let _ = thread;
}

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    File,
    Directory,
    Link,
    #[cfg_attr(windows, allow(dead_code))]
    Other,
    /// Nothing, with the system's own error number for it.
    Absent(i32),
}

#[cfg(windows)]
mod sys {
    use super::*;
    use std::os::windows::{ffi::OsStrExt, fs::OpenOptionsExt};

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetFileAttributesW(path: *const u16) -> u32;
        fn MoveFileExW(from: *const u16, to: *const u16, flags: u32) -> i32;
        fn QueryPerformanceCounter(ticks: *mut i64) -> i32;
        fn QueryPerformanceFrequency(ticks: *mut i64) -> i32;
    }
    const READONLY: u32 = 1;
    const DIRECTORY: u32 = 0x10;
    const REPARSE_POINT: u32 = 0x400;
    pub const NOT_DIRECTORY: i32 = 0;
    pub const NOT_FILE: i32 = 0;
    pub const REFUSED_LINK: i32 = 0;

    pub fn os(path: &[u8]) -> Result<PathBuf> {
        str::from_utf8(path).map(PathBuf::from).map_err(|_| Status::Invalid)
    }
    /// With its NUL. A long path takes the form without a length limit, at the same length as in the standard library.
    pub fn wide(path: &[u8]) -> Result<Vec<u16>> {
        const LEGACY_LIMIT: usize = 248;
        let path = os(path)?;
        let wide: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
        if wide.len() < LEGACY_LIMIT {
            return Ok(wide);
        }
        let full = std::path::absolute(path).map_err(|_| Status::Invalid)?;
        Ok(r"\\?\".encode_utf16().chain(full.as_os_str().encode_wide()).chain([0]).collect())
    }
    fn attributes(path: &[u8]) -> Result<io::Result<u32>> {
        let path = wide(path)?;
        // SAFETY: a text with its NUL.
        let found = unsafe { GetFileAttributesW(path.as_ptr()) };
        Ok(if found == u32::MAX { Err(io::Error::last_os_error()) } else { Ok(found) })
    }
    /// What is there: the entry itself, not what a link leads to.
    pub fn kind(path: &[u8]) -> Result<io::Result<Kind>> {
        Ok(attributes(path)?
            .map(|a| {
                if a & REPARSE_POINT != 0 {
                    Kind::Link
                } else if a & DIRECTORY != 0 {
                    Kind::Directory
                } else {
                    Kind::File
                }
            })
            .or_else(|e| match e.raw_os_error() {
                Some(n @ (2 | 3)) => Ok(Kind::Absent(n)), /* no such file, no such path */
                _ => Err(e),
            }))
    }
    pub fn rights(path: &[u8]) -> (bool, bool, bool) {
        let found = attributes(path).ok().and_then(|a| a.ok());
        (found.is_some(), found.is_some(), found.is_some_and(|a| a & READONLY == 0))
    }
    pub fn make_directory(path: &[u8]) -> io::Result<bool> {
        fs::create_dir(os(path).map_err(|_| io::ErrorKind::InvalidInput)?).map(|()| true)
    }
    /// Drive letter, no "." or ".." (checked before), '/' between names and none at the end.
    pub fn canonical(path: &[u8]) -> Result<Vec<u8>> {
        if !matches!(path, [drive, b':', b'/' | b'\\', ..] if drive.is_ascii_alphabetic()) {
            return Err(Status::Invalid);
        }
        let full = std::path::absolute(os(path)?).map_err(|_| Status::Invalid)?;
        let mut out = full.into_os_string().into_string().map_err(|_| Status::Invalid)?.replace('\\', "/").into_bytes();
        while out.len() > 3 && out.ends_with(b"/") {
            out.pop();
        }
        Ok(out)
    }
    /// The first component that `check` looks at ends here or later ("C:/").
    pub const FIRST: usize = 3;
    pub fn private(options: &mut OpenOptions) -> &mut OpenOptions {
        options.share_mode(0)
    }
    pub fn replace(from: &[u8], to: &[u8]) -> io::Result<()> {
        const REPLACE_EXISTING: u32 = 1;
        const WRITE_THROUGH: u32 = 8;
        let bad = |_| io::Error::from(io::ErrorKind::InvalidInput);
        let (from, to) = (wide(from).map_err(bad)?, wide(to).map_err(bad)?);
        patiently(|| {
            // SAFETY: two texts with their NUL.
            if unsafe { MoveFileExW(from.as_ptr(), to.as_ptr(), REPLACE_EXISTING | WRITE_THROUGH) } == 0 { Err(io::Error::last_os_error()) } else { Ok(()) }
        })
    }
    /// Again for a moment: a scanner that reads the new or the old file holds it for a few milliseconds.
    pub fn patiently(mut act: impl FnMut() -> io::Result<()>) -> io::Result<()> {
        const ACCESS_DENIED: i32 = 5;
        const SHARING_VIOLATION: i32 = 32;
        for _ in 0..25 {
            match act() {
                Err(e) if matches!(e.raw_os_error(), Some(ACCESS_DENIED | SHARING_VIOLATION)) => std::thread::sleep(std::time::Duration::from_millis(10)),
                done => return done,
            }
        }
        act()
    }
    pub fn sync_parent(_: &[u8]) -> Result<()> {
        Ok(())
    }
    pub fn monotonic_ns() -> u64 {
        let (mut ticks, mut frequency) = (0, 0);
        // SAFETY: two results.
        if unsafe { QueryPerformanceCounter(&mut ticks) == 0 || QueryPerformanceFrequency(&mut frequency) == 0 } || frequency <= 0 {
            return 0;
        }
        (ticks as u128 * 1_000_000_000 / frequency as u128) as u64
    }
}

#[cfg(unix)]
mod sys {
    use super::*;
    use std::{
        ffi::{CString, OsStr, c_char, c_int},
        os::unix::{
            ffi::OsStrExt,
            fs::{DirBuilderExt, OpenOptionsExt},
        },
    };

    unsafe extern "C" {
        fn access(path: *const c_char, mode: c_int) -> c_int;
        fn clock_gettime(clock: c_int, out: *mut Time) -> c_int;
    }
    #[repr(C)]
    struct Time {
        seconds: i64,
        nanoseconds: i64,
    }
    const O_DIRECTORY: c_int = if cfg!(fgo_ps5) { 0x2_0000 } else if cfg!(target_arch = "aarch64") { 0o40000 } else { 0o200000 };
    pub const O_NOFOLLOW: c_int = if cfg!(fgo_ps5) { 0x100 } else if cfg!(target_arch = "aarch64") { 0o100000 } else { 0o400000 };
    const ENOENT: i32 = 2;
    const EINVAL: i32 = 22;
    pub const NOT_DIRECTORY: i32 = 20;
    pub const NOT_FILE: i32 = EINVAL;
    pub const REFUSED_LINK: i32 = if cfg!(fgo_ps5) { 62 } else { 40 };

    pub fn os(path: &[u8]) -> Result<PathBuf> {
        Ok(OsStr::from_bytes(path).into())
    }
    pub fn kind(path: &[u8]) -> Result<io::Result<Kind>> {
        Ok(match fs::symlink_metadata(os(path)?).map(|m| m.file_type()) {
            Ok(t) if t.is_symlink() => Ok(Kind::Link),
            Ok(t) if t.is_dir() => Ok(Kind::Directory),
            Ok(t) if t.is_file() => Ok(Kind::File),
            Ok(_) => Ok(Kind::Other),
            Err(e) if e.raw_os_error() == Some(ENOENT) => Ok(Kind::Absent(ENOENT)),
            Err(e) => Err(e),
        })
    }
    pub fn rights(path: &[u8]) -> (bool, bool, bool) {
        const READ: c_int = 4;
        const WRITE: c_int = 2;
        let there = kind(path).is_ok_and(|k| k.is_ok_and(|k| !matches!(k, Kind::Absent(_))));
        let Ok(path) = CString::new(path) else { return (false, false, false) };
        // SAFETY: a C string.
        let may = |mode| unsafe { access(path.as_ptr(), mode) } == 0;
        (there, may(READ), may(WRITE))
    }
    /// false: it was there already.
    pub fn make_directory(path: &[u8]) -> io::Result<bool> {
        match fs::DirBuilder::new().mode(0o700).create(OsStr::from_bytes(path)) {
            Err(e) if e.kind() == io::ErrorKind::AlreadyExists => Ok(false),
            other => other.map(|()| true),
        }
    }
    /// Links in a root are resolved here (Bazzite's /home is one), so that `check`, which refuses links, only judges what
    /// lies inside it. What does not exist yet is added to its nearest existing ancestor.
    pub fn canonical(path: &[u8]) -> Result<Vec<u8>> {
        if !path.starts_with(b"/") || path.contains(&b'\\') {
            return Err(failure("path", path, Status::Invalid, 0));
        }
        let names: Vec<&[u8]> = path.split(|&c| c == b'/').filter(|n| !n.is_empty()).collect();
        let below = |names: &[&[u8]]| names.iter().flat_map(|n| [b"/", *n].concat()).collect::<Vec<u8>>();
        for existing in (0..=names.len()).rev() {
            let probe = if existing == 0 { b"/".to_vec() } else { below(&names[..existing]) };
            match fs::canonicalize(OsStr::from_bytes(&probe)) {
                Ok(real) => {
                    let mut out = real.as_os_str().as_bytes().to_vec();
                    if existing < names.len() {
                        if out == b"/" {
                            out.clear();
                        }
                        out.extend(below(&names[existing..]));
                    }
                    return Ok(out);
                }
                Err(e) if e.raw_os_error() == Some(ENOENT) && existing != 0 => {}
                Err(e) => return Err(failure("realpath", &probe, Status::Invalid, e.raw_os_error().unwrap_or(0))),
            }
        }
        Err(Status::Invalid)
    }
    pub const FIRST: usize = 1;
    pub fn private(options: &mut OpenOptions) -> &mut OpenOptions {
        options.mode(0o600).custom_flags(O_NOFOLLOW)
    }
    pub fn patiently(mut act: impl FnMut() -> io::Result<()>) -> io::Result<()> {
        act()
    }
    pub fn replace(from: &[u8], to: &[u8]) -> io::Result<()> {
        fs::rename(OsStr::from_bytes(from), OsStr::from_bytes(to))
    }
    /// Makes a new name in a directory survive a power cut.
    pub fn sync_parent(path: &[u8]) -> Result<()> {
        let parent = match path.iter().rposition(|&c| c == b'/') {
            Some(0) => &path[..1],
            Some(at) => &path[..at],
            None => return Err(failure("parent", path, Status::Invalid, EINVAL)),
        };
        if cfg!(fgo_ps5) {
            return Ok(()); /* a title may not be allowed to; the files themselves are kept safe */
        }
        let directory = OpenOptions::new().read(true).custom_flags(O_DIRECTORY | O_NOFOLLOW).open(OsStr::from_bytes(parent));
        directory.map_err(|e| failed("open-directory", parent, &e))?.sync_all().map_err(|e| failed("fsync-directory", parent, &e))
    }
    pub fn monotonic_ns() -> u64 {
        const MONOTONIC: c_int = if cfg!(fgo_ps5) { 4 } else { 1 };
        let mut t = Time { seconds: 0, nanoseconds: 0 };
        // SAFETY: one result.
        if unsafe { clock_gettime(MONOTONIC, &mut t) } != 0 { 0 } else { t.seconds as u64 * 1_000_000_000 + t.nanoseconds as u64 }
    }
}
#[cfg(windows)]
pub(crate) use sys::wide;
pub use sys::{monotonic_ns, os, patiently};

/// The canonical form of an absolute root given by the user.
pub fn root(path: &[u8]) -> Result<Vec<u8>> {
    clear();
    let dots = |name: &[u8]| matches!(name, b"." | b"..");
    if path.len() >= PATH_BYTES || path.split(|c| matches!(c, b'/' | b'\\')).any(dots) {
        return Err(failure("path", path, Status::Invalid, 0));
    }
    sys::canonical(path).and_then(|out| if out.len() < PATH_BYTES { Ok(out) } else { Err(Status::Invalid) })
}

const STAT: &str = if cfg!(windows) { "stat" } else { "lstat" };

/// Looks at every component: no link, directories where they must be. `create` makes the missing directories.
/// This is a guard against aliases, not a sandbox against someone changing the tree meanwhile.
fn check(path: &[u8], create: bool, directory: bool) -> Result<()> {
    if path.len() >= PATH_BYTES {
        return Err(failure("path", path, Status::Invalid, 0));
    }
    let last = path.len();
    for end in (sys::FIRST..=last).filter(|&i| i == last || path[i] == b'/') {
        let (current, inner) = (&path[..end], end < last || directory);
        let look = || match sys::kind(current) {
            Ok(found) => found.map_err(|e| failed(STAT, current, &e)),
            Err(status) => Err(failure("path", current, status, 0)),
        };
        let mut found = look()?;
        if let (Kind::Absent(error), true) = (found, inner) {
            if create && sys::make_directory(current).map_err(|e| failed("mkdir", current, &e))? {
                /* each new directory is kept as safely as the save in it */
                sys::sync_parent(current)?;
            }
            found = look()?;
            if let Kind::Absent(_) = found {
                return Err(failure(STAT, current, Status::IoError, error));
            }
        }
        match found {
            Kind::Absent(_) => {}
            Kind::Link => return Err(failure("refuse-link", current, Status::Invalid, sys::REFUSED_LINK)),
            kind if inner && kind != Kind::Directory => return Err(failure("require-directory", current, Status::Invalid, sys::NOT_DIRECTORY)),
            kind if !inner && kind != Kind::File => return Err(failure("require-file", current, Status::Invalid, sys::NOT_FILE)),
            _ => {}
        }
    }
    Ok(())
}
pub fn directory(path: &[u8], create: bool) -> Result<()> {
    clear();
    check(path, create, true)
}

/// A whole file of at most `capacity` bytes; a longer one is Unavailable.
pub fn read(path: &[u8], capacity: u64) -> Result<Vec<u8>> {
    clear();
    if capacity > FILE_LIMIT {
        return Err(Status::Invalid);
    }
    check(path, false, false)?;
    let file = File::open(os(path)?).map_err(|e| failed("open", path, &e))?;
    let mut data = Vec::new();
    file.take(capacity + 1).read_to_end(&mut data).map_err(|e| failed("read", path, &e))?;
    if data.len() as u64 > capacity { Err(failure("read-capacity", path, Status::Unavailable, 0)) } else { Ok(data) }
}
pub fn write(path: &[u8], data: &[u8], append: bool) -> Result<()> {
    clear();
    if data.len() as u64 > FILE_LIMIT {
        return Err(Status::Invalid);
    }
    check(path, true, false)?;
    let mut how = OpenOptions::new();
    if append {
        how.append(true)
    } else {
        how.write(true).truncate(true)
    };
    let mut file = how.create(true).open(os(path)?).map_err(|e| failed("open", path, &e))?;
    file.write_all(data).map_err(|e| failed("write", path, &e))
}

/// Unavailable only when there is no such file; one that is too long or cannot be read is an error.
pub fn save_read(path: &[u8], capacity: u64) -> Result<Vec<u8>> {
    clear();
    if capacity > FILE_LIMIT {
        return Err(Status::Invalid);
    }
    let checked = check(path, false, false);
    if matches!(checked, Ok(()) | Err(Status::IoError)) && matches!(sys::kind(path)?, Ok(Kind::Absent(_))) {
        clear();
        return Err(Status::Unavailable);
    }
    checked?;
    read(path, capacity).map_err(|e| if e == Status::Unavailable { failure("read-capacity", path, Status::Invalid, 0) } else { e })
}

/// The new contents in a temporary file beside it, flushed, then renamed over it. A temporary file that exists belongs to
/// another writer and is left alone; the live save is never shortened in place.
pub fn save_replace(path: &[u8], data: &[u8]) -> Result<()> {
    static SEQUENCE: AtomicU64 = AtomicU64::new(0);
    clear();
    if data.len() as u64 > FILE_LIMIT {
        return Err(Status::Invalid);
    }
    check(path, true, false)?;
    let temporary = [path, format!(".tmp.{}.{}", std::process::id(), SEQUENCE.fetch_add(1, Relaxed) + 1).as_bytes()].concat();
    if temporary.len() >= PATH_BYTES {
        return Err(Status::Invalid);
    }
    check(&temporary, false, false)?;
    let place = os(&temporary)?;
    let mut how = OpenOptions::new();
    let mut file = sys::private(how.write(true).create_new(true)).open(&place).map_err(|e| failed("open-temp", &temporary, &e))?;
    let written = file.write_all(data).map_err(|e| ("write-temp", e)).and_then(|()| file.sync_all().map_err(|e| ("fsync-temp", e)));
    drop(file);
    if let Err((operation, e)) = written.and_then(|()| sys::replace(&temporary, path).map_err(|e| ("rename-save", e))) {
        let _ = fs::remove_file(&place);
        return Err(failed(operation, path, &e));
    }
    sys::sync_parent(path)
}

pub(crate) mod ffi {
    use super::*;
    use crate::blob::give;
    use std::{
        ffi::{CStr, c_char},
        slice,
    };

    unsafe fn text<'a>(p: *const c_char) -> Option<&'a [u8]> {
        // SAFETY: null or a C string, from the exported functions.
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_bytes())
    }
    fn no_path() -> Status {
        record(b"path", None, Status::Invalid as u32, 0);
        Status::Invalid
    }
    /// The data argument of a write.
    unsafe fn bytes<'a>(data: *const u8, bytes: u64) -> Option<&'a [u8]> {
        match bytes {
            0 => Some(&[]),
            1..=FILE_LIMIT if !data.is_null() => Some(unsafe { slice::from_raw_parts(data, bytes as usize) }), // SAFETY: the caller's promise.
            _ => None,
        }
    }

    /// # Safety
    /// Every function here: paths are null or C strings, results null or writable with the size the header names.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_io_error_get(out: *mut IoError) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            LAST.with_borrow(|e| unsafe { out.write(e.clone()) });
        }
    }
    /// # Safety
    /// See `fgo_host_io_error_get`; the status is any number.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_io_error_record(operation: *const c_char, path: *const c_char, status: u32, native_error: u32) {
        // SAFETY: the caller's promise.
        let (operation, path) = unsafe { (text(operation).unwrap_or_default(), text(path)) };
        record(operation, path, status, native_error);
    }
    /// # Safety
    /// See `fgo_host_io_error_get`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_root(path: *const c_char, out: *mut c_char) -> Status {
        clear();
        // SAFETY: the caller's promise; `root` never returns more than fits with a NUL.
        unsafe {
            let Some(path) = text(path).filter(|_| !out.is_null()) else { return no_path() };
            root(path)
                .map(|full| {
                    std::ptr::copy_nonoverlapping(full.as_ptr(), out.cast(), full.len());
                    out.add(full.len()).write(0);
                })
                .into()
        }
    }
    /// # Safety
    /// See `fgo_host_io_error_get`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_directory(path: *const c_char, create: u32) -> Status {
        clear();
        // SAFETY: the caller's promise.
        let Some(path) = (unsafe { text(path) }) else { return no_path() };
        directory(path, create != 0).into()
    }
    unsafe fn read_with(how: fn(&[u8], u64) -> Result<Vec<u8>>, path: &[u8], out: *mut u8, capacity: u64, count: *mut u64) -> Status {
        // SAFETY: the promise of the two functions below; the result is no longer than `capacity`.
        how(path, capacity).and_then(|data| unsafe { give(&data, out, capacity, count) }).into()
    }
    /// # Safety
    /// See `fgo_host_io_error_get`; `out` holds `capacity` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_read(path: *const c_char, out: *mut u8, capacity: u64, count: *mut u64) -> Status {
        clear();
        if count.is_null() || (out.is_null() && capacity != 0) {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let Some(path) = text(path) else { return no_path() };
            read_with(read, path, out, capacity, count)
        }
    }
    /// # Safety
    /// See `fgo_host_io_error_get`; `data` holds `count` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_write(path: *const c_char, data: *const u8, count: u64, append: u32) -> Status {
        clear();
        // SAFETY: the caller's promise.
        unsafe {
            let Some(data) = bytes(data, count) else { return Status::Invalid };
            let Some(path) = text(path) else { return no_path() };
            write(path, data, append != 0).into()
        }
    }
    /// # Safety
    /// See `fgo_host_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_save_read(path: *const c_char, out: *mut u8, capacity: u64, count: *mut u64) -> Status {
        clear();
        // SAFETY: the caller's promise.
        unsafe {
            match text(path) {
                Some(path) if !count.is_null() && (capacity == 0 || !out.is_null()) => read_with(save_read, path, out, capacity, count),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// See `fgo_host_write`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_host_save_replace(path: *const c_char, data: *const u8, count: u64) -> Status {
        clear();
        // SAFETY: the caller's promise.
        unsafe {
            match (text(path), bytes(data, count)) {
                (Some(path), Some(data)) => save_replace(path, data).into(),
                _ => Status::Invalid,
            }
        }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_host_monotonic_ns() -> u64 {
        monotonic_ns()
    }
}
#[cfg(feature = "engine")]
pub use ffi::{fgo_host_read, fgo_host_root, fgo_host_save_read, fgo_host_save_replace, fgo_host_write};
