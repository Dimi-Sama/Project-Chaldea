//! The host below `boot_files` on Linux. What the game must not notice:
//! - A root may be reached through a link (Bazzite's /home is one); below a root no component may be one, as on Windows.
//! - The game was made for file names without case: a name that is not there as spelled is looked for in any case.
//! - Its own folder keeps the Windows form it knows (the alias).
use super::{Entry, FileInfo, LIMIT, Mode, Outcome, Use, errno::*, names};
use std::{
    ffi::{CString, OsStr, c_char, c_int, c_void},
    fs::{self, File, Metadata, OpenOptions},
    io,
    os::{
        fd::IntoRawFd,
        unix::{ffi::OsStrExt, fs::MetadataExt},
    },
    path::Path,
    ptr::NonNull,
    sync::Mutex,
};

unsafe extern "C" {
    #[cfg_attr(fgo_ps5, link_name = "__error")]
    fn __errno_location() -> *mut c_int;
    fn fopen(path: *const c_char, mode: *const c_char) -> *mut c_void;
    fn close(descriptor: c_int) -> c_int;
    #[cfg(not(fgo_ps5))]
    fn syscall(number: std::ffi::c_long, ...) -> std::ffi::c_long;
    pub fn fseeko(file: *mut c_void, offset: i64, origin: c_int) -> c_int;
    pub fn ftello(file: *mut c_void) -> i64;
}
pub use {fseeko as seek, ftello as tell};

pub fn errno() -> i32 {
    // SAFETY: the C library's own variable of this thread.
    unsafe { *__errno_location() }
}
pub fn set_errno(value: i32) {
    // SAFETY: as above.
    unsafe { *__errno_location() = value }
}
fn number(error: io::Error) -> i32 {
    error.raw_os_error().unwrap_or(match error.kind() {
        io::ErrorKind::InvalidInput => EINVAL,
        _ => EIO,
    })
}
fn os(path: &[u8]) -> &Path {
    Path::new(OsStr::from_bytes(path))
}
fn entry_itself(path: &[u8]) -> Outcome<Metadata> {
    fs::symlink_metadata(os(path)).map_err(number)
}

/// The names of a folder. The game asks for many files that do not exist, in folders of up to 14,000 names, and each such
/// question would read the whole folder: a listing is kept while the folder's time of change stays the same.
struct Names {
    directory: Vec<u8>,
    changed: (i64, i64),
    sorted: Vec<Vec<u8>>,
}
struct Kept {
    listings: Vec<Names>,
    oldest: usize,
}
static KEPT: Mutex<Kept> = Mutex::new(Kept { listings: Vec::new(), oldest: 0 });
const KEPT_LISTINGS: usize = 128;

fn any_case(directory: &[u8], name: &[u8]) -> Outcome<Vec<u8>> {
    /* the time first: a change while reading makes the listing old, never wrong */
    let now = entry_itself(directory).map(|m| (m.mtime(), m.mtime_nsec()))?;
    let mut kept = KEPT.lock().unwrap_or_else(|e| e.into_inner());
    let known = kept.listings.iter().position(|l| l.directory == directory);
    let at = match known {
        Some(at) if kept.listings[at].changed == now => at,
        _ => {
            let entries = fs::read_dir(os(directory)).map_err(|e| if e.raw_os_error() == Some(ENOTDIR) { ENOTDIR } else { ENOENT })?;
            let mut sorted: Vec<Vec<u8>> = entries.map_while(Result::ok).map(|e| e.file_name().as_bytes().to_vec()).collect();
            names::sort_names(&mut sorted);
            let listing = Names { directory: directory.to_vec(), changed: now, sorted };
            match known {
                Some(at) => {
                    kept.listings[at] = listing;
                    at
                }
                None if kept.listings.len() < KEPT_LISTINGS => {
                    kept.listings.push(listing);
                    kept.listings.len() - 1
                }
                None => {
                    let at = kept.oldest;
                    kept.oldest = (at + 1) % KEPT_LISTINGS;
                    kept.listings[at] = listing;
                    at
                }
            }
        }
    };
    names::any_case(&kept.listings[at].sorted, name).map(<[u8]>::to_vec)
}

/// The Windows-form folder the game takes for its own.
pub fn alias(path: &[u8]) -> Outcome<Vec<u8>> {
    match path {
        [drive, b':', b'/' | b'\\', rest @ ..] if drive.is_ascii_alphabetic() && !rest.contains(&b':') && path.len() < LIMIT => {}
        _ => return Err(EACCES),
    }
    let mut out: Vec<u8> = path.iter().map(|&c| if c == b'/' { b'\\' } else { c }).collect();
    while out.len() > 3 && out.ends_with(b"\\") {
        out.pop();
    }
    Ok(out)
}
pub fn root(path: &[u8], of: Use) -> Outcome<Vec<u8>> {
    if !path.starts_with(b"/") || path.len() >= LIMIT {
        return Err(EINVAL);
    }
    let real = fs::canonicalize(os(path)).map_err(number)?;
    let out = real.as_os_str().as_bytes().to_vec();
    if out.len() >= LIMIT {
        return Err(ENAMETOOLONG);
    }
    if !real.is_dir() {
        return Err(ENOTDIR);
    }
    if of != Use::Pack {
        names::normal(&out, names::Place::Root)?;
    }
    Ok(out)
}
pub fn within(path: &[u8], root: &[u8]) -> bool {
    path.strip_prefix(root).is_some_and(|rest| matches!(rest, [] | [b'/', ..]))
}
/// The host's path for a checked name below a root: each component as spelled, else in any case; no link, folders before
/// the last one. `absent`: the last may be missing, and keeps its spelling.
pub fn place(root: &[u8], relative: &[u8], absent: bool) -> Outcome<Vec<u8>> {
    let mut path = root.to_vec();
    let mut rest = relative.split(|&c| c == b'/').filter(|n| !n.is_empty()).peekable();
    while let Some(name) = rest.next() {
        let last = rest.peek().is_none();
        let folder = path.len();
        let mut join = |name: &[u8]| {
            path.truncate(folder);
            path.push(b'/');
            path.extend(name);
            if path.len() < LIMIT { entry_itself(&path) } else { Err(ENAMETOOLONG) }
        };
        let mut found = join(name);
        if found.as_ref().is_err_and(|&e| e == ENOENT) {
            found = match any_case(&path[..folder], name) {
                Ok(spelled) => {
                    path.truncate(folder);
                    path.push(b'/');
                    path.extend(spelled);
                    entry_itself(&path)
                }
                Err(ENOENT) if last && absent => return Ok(path),
                Err(e) => return Err(e),
            };
        }
        match found {
            Ok(m) if m.is_symlink() => return Err(EACCES),
            Ok(m) if !last && !m.is_dir() => return Err(ENOTDIR),
            Ok(_) => {}
            Err(ENOENT) if last && absent => {}
            Err(e) => return Err(e),
        }
    }
    Ok(path)
}
pub fn exists(path: &[u8]) -> bool {
    entry_itself(path).is_ok()
}
pub fn is_file(path: &[u8]) -> bool {
    os(path).is_file()
}
pub fn copy_new(from: &[u8], to: &[u8]) -> Outcome<()> {
    let mut source = File::open(os(from)).map_err(number)?;
    let mut copy = OpenOptions::new().write(true).create_new(true).open(os(to)).map_err(number)?;
    let copied = io::copy(&mut source, &mut copy).map_err(number).and_then(|_| close_descriptor(copy.into_raw_fd()));
    copied.inspect_err(|_| {
        let _ = fs::remove_file(os(to));
    })
}

pub fn open_stream(path: &[u8], mode: &Mode) -> Outcome<NonNull<c_void>> {
    let path = CString::new(path).map_err(|_| EINVAL)?;
    /* no text mode here; closed in a program started by this one */
    let letters = [Some(mode.kind), mode.update.then_some(b'+'), mode.translation.filter(|&t| t == b'b'), Some(b'e')];
    let mode: Vec<u8> = letters.into_iter().flatten().chain([0]).collect();
    // SAFETY: two C strings.
    NonNull::new(unsafe { fopen(path.as_ptr(), mode.as_ptr().cast()) }).ok_or_else(errno)
}
pub fn open_descriptor(path: &[u8], mode: &Mode) -> Outcome<c_int> {
    let mut how = OpenOptions::new();
    match mode.kind {
        b'r' => how.read(true).write(mode.update),
        b'w' => how.write(true).read(mode.update).create(true).truncate(true),
        _ => how.append(true).read(mode.update).create(true),
    };
    let file = how.open(os(path)).map_err(number)?;
    /* the Windows C library refuses a folder */
    if file.metadata().is_ok_and(|m| m.is_dir()) { Err(EACCES) } else { Ok(file.into_raw_fd()) }
}
pub fn open_marker(path: &[u8]) -> Outcome<c_int> {
    File::create(os(path)).map(IntoRawFd::into_raw_fd).map_err(number)
}
pub fn close_descriptor(descriptor: c_int) -> Outcome<()> {
    // SAFETY: called once for a descriptor given up by its file.
    if unsafe { close(descriptor) } == 0 { Ok(()) } else { Err(errno()) }
}

/// The fields as the Windows C library reports them: always readable, writable unless read-only, "executable" for folders
/// and programs, the same for everyone; the drive's number (C: is 2) twice, no inode, one link, no owner.
pub fn info(path: &[u8]) -> Outcome<FileInfo> {
    let m = fs::metadata(os(path)).map_err(number)?;
    let name = path.rsplit(|&c| c == b'/').next().unwrap_or_default().to_ascii_lowercase();
    let program = [&b".exe"[..], b".cmd", b".bat", b".com"].iter().any(|end| name.ends_with(end));
    let own = 0o400 | if m.is_dir() || program { 0o100 } else { 0 } | if m.mode() & 0o222 != 0 { 0o200 } else { 0 };
    Ok(FileInfo {
        bytes: m.size(),
        accessed: m.atime(),
        modified: m.mtime(),
        created: m.ctime(),
        device: 2,
        remote_device: 2,
        inode: 0,
        mode: if m.is_dir() { 0x4000 } else { 0x8000 } | own | own >> 3 | own >> 6,
        links: 1,
        user: 0,
        group: 0,
        zero: 0,
    })
}
pub fn make_directory(path: &[u8]) -> Outcome<()> {
    fs::create_dir(os(path)).map_err(number)
}
pub fn remove_directory(path: &[u8]) -> Outcome<()> {
    fs::remove_dir(os(path)).map_err(number)
}
pub fn remove(path: &[u8]) -> Outcome<()> {
    if os(path).is_dir() { Err(EACCES) } else { fs::remove_file(os(path)).map_err(number) }
}
/// Windows' rename never replaces.
pub fn rename(from: &[u8], to: &[u8]) -> Outcome<()> {
    if exists(to) { Err(EACCES) } else { fs::rename(os(from), os(to)).map_err(number) }
}
fn of_errno(error: i32) -> u32 {
    match error {
        ENOENT => 2,
        ENOTDIR => 3,
        EXDEV => 17,
        EINVAL => super::INVALID_PARAMETER,
        ENOSPC => 112,
        EEXIST | ENOTEMPTY => 183,
        _ => super::ACCESS_DENIED,
    }
}
/// The console has one user of these files, and no call that refuses to replace.
#[cfg(fgo_ps5)]
fn move_without_replacing(from: &[u8], to: &[u8]) -> Outcome<()> {
    if exists(to) { Err(EEXIST) } else { fs::rename(os(from), os(to)).map_err(number) }
}
#[cfg(not(fgo_ps5))]
fn move_without_replacing(from: &[u8], to: &[u8]) -> Outcome<()> {
    const RENAMEAT2: std::ffi::c_long = if cfg!(target_arch = "aarch64") { 276 } else { 316 };
    const HERE: c_int = -100;
    const NO_REPLACE: u32 = 1;
    let (a, b) = (CString::new(from).map_err(|_| EINVAL)?, CString::new(to).map_err(|_| EINVAL)?);
    // SAFETY: renameat2(2) with two C strings.
    if unsafe { syscall(RENAMEAT2, HERE, a.as_ptr(), HERE, b.as_ptr(), NO_REPLACE) } == 0 {
        return Ok(());
    }
    match errno() {
        /* a file system without it: a second name, then the first one goes */
        ENOSYS | EINVAL => fs::hard_link(os(from), os(to)).and_then(|()| fs::remove_file(os(from))).map_err(number),
        e => Err(e),
    }
}
pub fn move_file(from: &[u8], to: &[u8], flags: u32) -> Result<(), u32> {
    if !exists(from) {
        return Err(2);
    }
    let through = flags & super::WRITE_THROUGH != 0;
    if through && let Ok(file) = File::open(os(from)) {
        let _ = file.sync_all();
    }
    if flags & super::REPLACE_EXISTING == 0 {
        move_without_replacing(from, to).map_err(of_errno)?;
    } else if os(to).is_dir() {
        return Err(super::ACCESS_DENIED);
    } else {
        fs::rename(os(from), os(to)).map_err(|e| of_errno(number(e)))?;
    }
    if through && let Some(Ok(folder)) = os(to).parent().map(File::open) {
        let _ = folder.sync_all();
    }
    Ok(())
}

pub struct Listing {
    entries: fs::ReadDir,
    mask: Vec<u8>,
}
impl Listing {
    pub fn open(directory: &[u8], mask: &[u8]) -> Outcome<Self> {
        let entries = fs::read_dir(os(directory)).map_err(|e| if e.raw_os_error() == Some(ENOTDIR) { ENOENT } else { number(e) })?;
        Ok(Self { entries, mask: mask.to_vec() })
    }
    pub fn next(&mut self) -> Outcome<Entry> {
        for entry in &mut self.entries {
            let name = entry.map_err(number)?.file_name().as_bytes().to_vec();
            if names::matches_mask(&self.mask, &name) {
                return Ok(Entry { name, ..Entry::default() });
            }
        }
        Err(ENOENT)
    }
    /// The rest of an entry, from its file.
    pub fn complete(&self, path: &[u8], mut entry: Entry) -> Option<Entry> {
        const READ_ONLY: u32 = 1;
        const FOLDER: u32 = 0x10;
        const ARCHIVE: u32 = 0x20;
        let m = fs::metadata(os(path)).ok()?;
        (entry.bytes, entry.attributes) = if m.is_dir() { (0, FOLDER) } else { (m.size(), ARCHIVE) };
        if m.mode() & 0o222 == 0 {
            entry.attributes |= READ_ONLY;
        }
        (entry.created, entry.accessed, entry.modified) = (m.ctime(), m.atime(), m.mtime());
        Some(entry)
    }
    pub fn close(self) -> Outcome<()> {
        Ok(())
    }
}
