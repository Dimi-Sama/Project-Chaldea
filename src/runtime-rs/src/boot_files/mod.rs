//! The files the game sees (contract: `src/runtime/boot_files.h`). Its folder is only read; what it writes goes to the
//! state root, which is read first; "Y:" is a folder of that root; an optional language pack stands before `rom/`.
//! The C library's own streams and error numbers come out, because the game's code uses them.
pub mod bridge;
mod names;
#[cfg(windows)]
#[path = "windows.rs"]
mod sys;
#[cfg(unix)]
#[path = "linux.rs"]
mod sys;

use names::Place;
pub(crate) use sys::{errno as host_errno, set_errno as set_host_errno};
use std::{
    cell::{Cell, RefCell},
    ffi::{c_int, c_void},
    ptr::NonNull,
};

const LIMIT: usize = 4096;
/// `_O_WRONLY | _O_CREAT | _O_TRUNC`, `_SH_DENYNO` and `_S_IREAD | _S_IWRITE`: the game's one direct open.
const MARKER_FLAGS: c_int = 0x301;
const MARKER_SHARE: c_int = 0x40;
const MARKER_PERMISSIONS: c_int = 0x180;
/* MoveFileEx: its flags and its errors */
const REPLACE_EXISTING: u32 = 1;
const WRITE_THROUGH: u32 = 8;
const PATH_NOT_FOUND: u32 = 3;
const ACCESS_DENIED: u32 = 5;
const INVALID_PARAMETER: u32 = 87;

/// The C library's error numbers, which the game reads.
#[allow(dead_code)]
mod errno {
    pub const ENOENT: i32 = 2;
    pub const EIO: i32 = 5;
    pub const EBADF: i32 = 9;
    pub const ENOMEM: i32 = 12;
    pub const EACCES: i32 = 13;
    pub const EBUSY: i32 = 16;
    pub const EEXIST: i32 = 17;
    pub const EXDEV: i32 = 18;
    pub const ENOTDIR: i32 = 20;
    pub const EINVAL: i32 = 22;
    pub const ENOSPC: i32 = 28;
    pub const ERANGE: i32 = 34;
    #[cfg(windows)]
    mod differing {
        pub const ENAMETOOLONG: i32 = 38;
        pub const ENOSYS: i32 = 40;
        pub const ENOTEMPTY: i32 = 41;
        pub const EILSEQ: i32 = 42;
        pub const ENOTSUP: i32 = 129;
        pub const EOVERFLOW: i32 = 132;
    }
    #[cfg(fgo_ps5)]
    mod differing {
        pub const ENAMETOOLONG: i32 = 63;
        pub const ENOSYS: i32 = 78;
        pub const ENOTEMPTY: i32 = 66;
        pub const EILSEQ: i32 = 86;
        pub const ENOTSUP: i32 = 45;
        pub const EOVERFLOW: i32 = 84;
    }
    #[cfg(all(unix, not(fgo_ps5)))]
    mod differing {
        pub const ENAMETOOLONG: i32 = 36;
        pub const ENOSYS: i32 = 38;
        pub const ENOTEMPTY: i32 = 39;
        pub const EILSEQ: i32 = 84;
        pub const ENOTSUP: i32 = 95;
        pub const EOVERFLOW: i32 = 75;
    }
    pub use differing::*;
}
use errno::*;
/// Or an error number.
type Outcome<T> = Result<T, i32>;

/// `fgo_boot_file_info`
#[repr(C)]
#[derive(Clone, Default)]
pub struct FileInfo {
    pub(crate) bytes: u64,
    pub(crate) accessed: i64,
    pub(crate) modified: i64,
    pub(crate) created: i64,
    pub(crate) device: u32,
    pub(crate) remote_device: u32,
    pub(crate) inode: u32,
    pub(crate) mode: u32,
    pub(crate) links: i32,
    pub(crate) user: i32,
    pub(crate) group: i32,
    pub(crate) zero: u32,
}
/// One name of a folder.
#[derive(Default)]
struct Entry {
    name: Vec<u8>,
    bytes: u64,
    attributes: u32,
    created: i64,
    accessed: i64,
    modified: i64,
}

/// How a file is opened.
struct Mode {
    /// 'r', 'w' or 'a'
    kind: u8,
    update: bool,
    /// 'b' or 't'
    translation: Option<u8>,
}
impl Mode {
    /// `fopen`: the first letter, then '+' and one of 'b' and 't', each once.
    fn stream(text: &[u8]) -> Outcome<Self> {
        let (&kind, rest) = text.split_first().filter(|(k, _)| text.len() <= 5 && b"rwa".contains(k)).ok_or(EINVAL)?;
        let count = |letter| rest.iter().filter(|&&c| c == letter).count();
        let (plus, binary, translated) = (count(b'+'), count(b'b'), count(b't'));
        if plus > 1 || binary + translated > 1 || plus + binary + translated != rest.len() {
            return Err(EINVAL);
        }
        let translation = if binary == 1 {
            Some(b'b')
        } else if translated == 1 {
            Some(b't')
        } else {
            None
        };
        Ok(Self { kind, update: plus == 1, translation })
    }
    /// Any mode of the Windows C library; the caller's own stream does what the other letters ask.
    fn descriptor(text: &[u8]) -> Outcome<Self> {
        let (&kind, rest) = text.split_first().filter(|(k, _)| b"rwa".contains(k)).ok_or(EINVAL)?;
        let letters = rest.split(|&c| c == b',').next().unwrap_or_default();
        let plus = letters.iter().filter(|&&c| c == b'+').count();
        if plus > 1 || !letters.iter().all(|c| b"+btcnSRTDNx".contains(c)) {
            return Err(EINVAL);
        }
        Ok(Self { kind, update: plus == 1, translation: None })
    }
    fn writes(&self) -> bool {
        self.kind != b'r' || self.update
    }
}

#[derive(Clone, Copy, PartialEq)]
#[repr(u32)]
enum Root {
    Data,
    State,
    Cache,
    Log,
    Language,
}
/// What a root is for.
#[derive(Clone, Copy, PartialEq)]
enum Use {
    Game,
    Written,
    Pack,
}
/// Where a name of the game leads.
struct Found {
    root: Root,
    relative: Vec<u8>,
    path: Vec<u8>,
}
fn on_drive_y(guest: &[u8]) -> bool {
    matches!(guest, [b'Y' | b'y', b':', ..])
}

/// `fgo_boot_files`. The caller does one operation at a time, but may use an open file meanwhile.
pub struct Files {
    /// data, state, cache, log
    roots: [Vec<u8>; 4],
    language: Option<Vec<u8>>,
    keeps_font: bool,
    /// Files the pack has but was not made for in this game (`fgo_boot_files_desc.language_kept_utf8`).
    kept: Vec<Vec<u8>>,
    alias: Vec<u8>,
    open: RefCell<Vec<NonNull<OpenFile>>>,
    finds: RefCell<Vec<NonNull<Find>>>,
    descriptors: RefCell<Vec<Descriptor>>,
}
struct Descriptor {
    native: c_int,
    /// Closing it failed: the number may already belong to another file, so it is never closed again.
    uncertain: bool,
}
/// `fgo_boot_file`
pub struct OpenFile {
    owner: NonNull<Files>,
    native: NonNull<c_void>,
    writable: bool,
    /// The game's C++ library closes it.
    transferred: Cell<bool>,
}
/// `fgo_boot_find`
pub struct Find {
    owner: NonNull<Files>,
    root: Root,
    directory: Vec<u8>,
    listing: sys::Listing,
}

impl Files {
    fn new(roots: [&[u8]; 4], alias: &[u8], language: Option<&[u8]>, keeps_font: bool, kept: &[u8]) -> Outcome<Self> {
        let apart = |a: &[u8], b: &[u8]| if sys::within(a, b) || sys::within(b, a) { Err(EACCES) } else { Ok(()) };
        let mut known: [Vec<u8>; 4] = Default::default();
        for (i, given) in roots.into_iter().enumerate() {
            let root = sys::root(given, if i == 0 { Use::Game } else { Use::Written })?;
            known[..i].iter().try_for_each(|other| apart(&root, other))?;
            known[i] = root;
        }
        let alias = sys::alias(alias).map_err(|_| EACCES)?;
        /* read only, like the game's folder: never one of the written roots */
        let language = language.map(|given| sys::root(given, Use::Pack)).transpose()?;
        if let Some(pack) = &language {
            known[1..].iter().try_for_each(|other| apart(pack, other))?;
        }
        let kept = kept.split(|b| *b == b'\n').filter(|name| !name.is_empty()).map(<[u8]>::to_owned).collect();
        Ok(Self { roots: known, language, keeps_font, kept, alias, open: RefCell::default(), finds: RefCell::default(), descriptors: RefCell::default() })
    }
    fn place(&self, root: Root, relative: &[u8], absent: bool) -> Outcome<Vec<u8>> {
        let base = if root == Root::Language { self.language.as_ref().ok_or(EINVAL)? } else { &self.roots[root as usize] };
        sys::place(base, &names::normal(relative, if root == Root::State { Place::State } else { Place::Game })?, absent)
    }
    /// An absolute path the game was given: its own folder, or on Windows one of the roots.
    fn absolute<'a>(&self, guest: &'a [u8], write: bool) -> Option<(Root, &'a [u8])> {
        let usual = if write { Root::State } else { Root::Data };
        let own = names::below(guest, &self.alias).map(|rest| (usual, rest));
        if cfg!(unix) {
            return own;
        }
        let places = [usual, Root::State, Root::Cache, Root::Log];
        own.or_else(|| self.roots.iter().zip(places).find_map(|(root, place)| Some((place, names::below(guest, root)?))))
    }
    fn find(&self, guest: &[u8], write: bool) -> Outcome<Found> {
        if guest.len() >= LIMIT {
            return Err(EINVAL);
        }
        let (mut root, relative) = match guest {
            [_, b':', rest @ ..] if on_drive_y(guest) && matches!(rest, [] | [b'/' | b'\\', ..]) => {
                let inner = names::normal(rest, Place::DriveY)?;
                if inner.len() + 9 >= LIMIT {
                    return Err(ENAMETOOLONG);
                }
                (Root::State, if inner.is_empty() { b"drive_y".to_vec() } else { [b"drive_y/", &inner[..]].concat() })
            }
            [_, b':', ..] => {
                if cfg!(windows) && str::from_utf8(guest).is_err() {
                    return Err(EINVAL);
                }
                let (root, rest) = self.absolute(guest, write).ok_or(EACCES)?;
                (root, names::normal(rest, Place::Game)?)
            }
            [b'/' | b'\\', ..] => return Err(EACCES),
            _ => (if write { Root::State } else { Root::Data }, names::normal(guest, Place::Game)?),
        };
        if root == Root::Data {
            match self.place(Root::State, &relative, true) {
                Ok(path) if sys::exists(&path) => return Ok(Found { root: Root::State, relative, path }),
                Err(e) if e != ENOENT => return Err(e),
                _ => {}
            }
            /* the pack: plain files under rom/ only, and not the font when the game keeps its own */
            let under = |folder: &[u8]| relative.get(..folder.len()).is_some_and(|start| start.eq_ignore_ascii_case(folder));
            if self.language.is_some()
                && under(b"rom/")
                && !(self.keeps_font && under(b"rom/font/"))
                && !self.kept.iter().any(|name| name.eq_ignore_ascii_case(&relative))
                && let Ok(path) = self.place(Root::Language, &relative, true)
                && sys::is_file(&path)
            {
                root = Root::Language;
            }
        }
        let path = self.place(root, &relative, true)?;
        Ok(Found { root, relative, path })
    }
    fn path(&self, guest: &[u8], write: bool) -> Outcome<Vec<u8>> {
        let found = self.find(guest, write)?;
        if write && (found.root == Root::Data || found.relative.is_empty()) { Err(EACCES) } else { Ok(found.path) }
    }
    /// The path to open. A file of the game's folder that is opened to be changed is first copied to the state root.
    fn path_for(&self, guest: &[u8], mode: &Mode) -> Outcome<Vec<u8>> {
        let path = self.path(guest, mode.writes())?;
        if mode.writes() && mode.kind != b'w' && !on_drive_y(guest) && !sys::exists(&path) {
            let found = self.find(guest, true)?;
            if found.root == Root::State {
                match self.place(Root::Data, &found.relative, true) {
                    Ok(source) if sys::exists(&source) => sys::copy_new(&source, &path)?,
                    Err(e) if e != ENOENT => return Err(e),
                    _ => {}
                }
            }
        }
        Ok(path)
    }
    fn open_marker(&self, guest: &[u8]) -> Outcome<c_int> {
        let native = sys::open_marker(&self.path(guest, true)?)?;
        self.descriptors.borrow_mut().push(Descriptor { native, uncertain: false });
        Ok(native)
    }
    fn uncertain(&self) -> bool {
        self.descriptors.borrow().iter().any(|d| d.uncertain)
    }
    fn close_descriptor(&self, native: c_int) -> Outcome<()> {
        let mut all = self.descriptors.borrow_mut();
        let at = all.iter().rposition(|d| d.native == native).ok_or(EBADF)?;
        if all[at].uncertain {
            return Err(EBUSY);
        }
        sys::close_descriptor(native).inspect_err(|_| all[at].uncertain = true)?;
        all.remove(at);
        Ok(())
    }
    fn move_file(&self, from: &[u8], to: &[u8], flags: u32) -> Result<(), u32> {
        let place = |guest| self.path(guest, true).map_err(|e| if e == ENOENT { PATH_NOT_FOUND } else { ACCESS_DENIED });
        sys::move_file(&place(from)?, &place(to)?, flags)
    }
    /// The folder, what to look for in it, and the open listing.
    fn search(&self, pattern: &[u8]) -> Outcome<(Root, Vec<u8>, sys::Listing)> {
        if pattern.len() >= LIMIT {
            return Err(EINVAL);
        }
        let (folder, mask) = match pattern.iter().rposition(|c| matches!(c, b'/' | b'\\')) {
            Some(cut) => (&pattern[..cut], &pattern[cut + 1..]),
            None => (&b""[..], pattern),
        };
        if mask.is_empty() || mask.contains(&b':') {
            return Err(EACCES);
        }
        let found = self.find(folder, false)?;
        let listing = sys::Listing::open(&self.place(found.root, &found.relative, false)?, mask)?;
        Ok((found.root, found.relative, listing))
    }
    /// The next name the game may see: what it may not open, and links, are left out.
    fn next(&self, root: Root, directory: &[u8], listing: &mut sys::Listing) -> Outcome<Entry> {
        loop {
            let entry = listing.next()?;
            if matches!(&entry.name[..], b"." | b"..") || entry.name.len() >= NAME_BYTES || directory.len() + entry.name.len() + 2 >= LIMIT {
                continue;
            }
            let child = if directory.is_empty() { entry.name.clone() } else { [directory, b"/", &entry.name].concat() };
            if let Ok(path) = self.place(root, &child, false)
                && let Some(entry) = listing.complete(&path, entry)
            {
                return Ok(entry);
            }
        }
    }
}
const NAME_BYTES: usize = 1024;

pub mod ffi {
    use super::*;
    use crate::Status;
    use std::{
        ffi::{CStr, c_char},
        ptr::null_mut,
    };

    unsafe extern "C" {
        fn fread(to: *mut c_void, size: usize, count: usize, file: *mut c_void) -> usize;
        fn fwrite(from: *const c_void, size: usize, count: usize, file: *mut c_void) -> usize;
        fn fflush(file: *mut c_void) -> c_int;
        fn fclose(file: *mut c_void) -> c_int;
    }
    /// `fgo_boot_files_desc`
    #[repr(C)]
    pub struct Description {
        pub(crate) data: *const c_char,
        pub(crate) state: *const c_char,
        pub(crate) cache: *const c_char,
        pub(crate) log: *const c_char,
        pub(crate) guest_app: *const c_char,
        pub(crate) language: *const c_char,
        pub(crate) language_keeps_game_font: u32,
        pub(crate) language_kept: *const c_char,
    }
    /// `fgo_boot_file_entry`
    #[repr(C)]
    pub struct CEntry {
        pub(crate) name: [u8; NAME_BYTES],
        pub(crate) bytes: u64,
        pub(crate) attributes: u32,
        pub(crate) zero: u32,
        pub(crate) created: i64,
        pub(crate) accessed: i64,
        pub(crate) modified: i64,
    }
    const _: () = assert!(size_of::<FileInfo>() == 64 && size_of::<CEntry>() == 1064 && size_of::<Description>() == 64);

    /// 0, or -1 with the error number where the C library keeps it.
    pub fn answer(result: Outcome<()>) -> c_int {
        result.map_or_else(
            |e| {
                sys::set_errno(e);
                -1
            },
            |()| 0,
        )
    }
    fn pointer<T>(result: Outcome<*mut T>) -> *mut T {
        result.unwrap_or_else(|e| {
            sys::set_errno(e);
            null_mut()
        })
    }
    /// # Safety
    /// Null or a C string that outlives the call.
    unsafe fn text<'a>(p: *const c_char) -> Outcome<&'a [u8]> {
        // SAFETY: not null; the caller's promise.
        if p.is_null() { Err(EINVAL) } else { Ok(unsafe { CStr::from_ptr(p) }.to_bytes()) }
    }
    /// # Safety
    /// Null or a live object of this module.
    unsafe fn known<'a, T>(p: *const T) -> Outcome<&'a T> {
        // SAFETY: the caller's promise. Only shared references are ever made; what changes is in cells.
        unsafe { p.as_ref() }.ok_or(EINVAL)
    }
    /// Takes an object out of its owner's list; false: it was not there.
    fn forget<T>(list: &RefCell<Vec<NonNull<T>>>, item: *const T) -> bool {
        let mut list = list.borrow_mut();
        let at = list.iter().rposition(|p| std::ptr::eq(p.as_ptr(), item));
        at.map(|at| list.remove(at)).is_some()
    }
    /// The list is free again when this returns, so that the item can be taken out of it.
    fn last<T, U>(list: &RefCell<Vec<T>>, what: fn(&T) -> U) -> Option<U> {
        list.borrow().last().map(what)
    }
    /// A place, and a number of bytes that exists.
    fn whole(p: *const c_void, size: u64, count: u64) -> bool {
        !p.is_null() && usize::try_from(size).is_ok_and(|s| usize::try_from(count).is_ok_and(|c| s.checked_mul(c).is_some()))
    }

    /// # Safety
    /// As the header says for every function here: valid or null pointers, C strings, objects this module gave out and that
    /// are not closed yet, and one operation at a time.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_create(d: *const Description, out: *mut *mut Files) -> Status {
        if d.is_null() || out.is_null() {
            sys::set_errno(EINVAL);
            return Status::Invalid;
        }
        // SAFETY: both checked, and the caller's promise for the texts.
        let made = unsafe {
            *out = null_mut();
            let d = &*d;
            (|| {
                let roots = [text(d.data)?, text(d.state)?, text(d.cache)?, text(d.log)?];
                let language = if d.language.is_null() { None } else { Some(text(d.language)?) };
                let kept = if d.language_kept.is_null() { &[][..] } else { text(d.language_kept)? };
                Files::new(roots, text(d.guest_app).unwrap_or_default(), language, d.language_keeps_game_font != 0, kept)
            })()
        };
        match made {
            // SAFETY: checked above.
            Ok(files) => unsafe { *out = Box::into_raw(Box::new(files)) },
            Err(e) => {
                sys::set_errno(e);
                return Status::Invalid;
            }
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_destroy(f: *mut Files) -> c_int {
        // SAFETY: the caller's promise; the lists hold live objects only.
        unsafe {
            let ready = known(f).and_then(|files| {
                if files.open.borrow().iter().any(|h| h.as_ref().transferred.get()) || files.uncertain() {
                    return Err(EBUSY);
                }
                while let Some(native) = last(&files.descriptors, |d| d.native) {
                    files.close_descriptor(native)?;
                }
                Ok(files)
            });
            let Ok(files) = ready else { return answer(ready.map(|_| ())) };
            let mut result = Ok(());
            while let Some(h) = last(&files.open, |h| *h) {
                if fgo_boot_files_close(h.as_ptr()) != 0 {
                    result = Err(sys::errno());
                }
            }
            while let Some(h) = last(&files.finds, |h| *h) {
                if fgo_boot_files_find_close(h.as_ptr()) != 0 {
                    result = Err(sys::errno());
                }
            }
            if result.is_ok() {
                drop(Box::from_raw(f));
            }
            answer(result)
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`; `capacity` bytes at `relative`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_resolve(
        f: *mut Files,
        guest: *const c_char,
        writing: u32,
        root: *mut u32,
        relative: *mut c_char,
        capacity: u64,
    ) -> c_int {
        // SAFETY: the caller's promise; a relative path is shorter than LIMIT.
        answer(unsafe {
            (|| {
                let (files, guest) = (known(f)?, text(guest)?);
                if root.is_null() || relative.is_null() || capacity < LIMIT as u64 || writing > 1 {
                    return Err(EINVAL);
                }
                let found = files.find(guest, writing == 1)?;
                *root = found.root as u32;
                relative.cast::<u8>().copy_from_nonoverlapping(found.relative.as_ptr(), found.relative.len());
                *relative.add(found.relative.len()) = 0;
                Ok(())
            })()
        })
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_open(f: *mut Files, guest: *const c_char, mode: *const c_char) -> *mut OpenFile {
        // SAFETY: the caller's promise.
        pointer(unsafe {
            (|| {
                let (files, mode) = (known(f)?, Mode::stream(text(mode)?)?);
                let native = sys::open_stream(&files.path_for(text(guest)?, &mode)?, &mode)?;
                let file = OpenFile { owner: NonNull::from(files), native, writable: mode.writes(), transferred: Cell::new(false) };
                let file = NonNull::from(Box::leak(Box::new(file)));
                files.open.borrow_mut().push(file);
                Ok(file.as_ptr())
            })()
        })
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_open_descriptor(f: *mut Files, guest: *const c_char, mode: *const c_char, out: *mut c_int) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe {
            (|| {
                *out.as_mut().ok_or(EINVAL)? = -1;
                let (files, guest, mode) = (known(f)?, text(guest)?, Mode::descriptor(text(mode)?)?);
                *out = sys::open_descriptor(&files.path_for(guest, &mode)?, &mode)?;
                Ok(())
            })()
        })
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_fd_open(
        f: *mut Files,
        guest: *const c_char,
        flags: c_int,
        share: c_int,
        permissions: c_int,
        secure: c_int,
        out: *mut c_int,
    ) -> c_int {
        // SAFETY: the caller's promise.
        let result = unsafe {
            (|| {
                *out.as_mut().ok_or(EINVAL)? = -1;
                let (files, guest) = (known(f)?, text(guest)?);
                if files.uncertain() {
                    return Err(EBUSY);
                }
                if (flags, share, permissions, secure) != (MARKER_FLAGS, MARKER_SHARE, MARKER_PERMISSIONS, 0) {
                    return Err(ENOTSUP);
                }
                *out = files.open_marker(guest)?;
                Ok(())
            })()
        };
        answer(result);
        result.err().unwrap_or(0)
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_fd_close(f: *mut Files, descriptor: c_int) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe { known(f) }.and_then(|files| files.close_descriptor(descriptor)))
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_stat(f: *mut Files, guest: *const c_char, out: *mut FileInfo) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe {
            (|| {
                let out = out.as_mut().ok_or(EINVAL)?;
                *out = sys::info(&known(f)?.path(text(guest)?, false)?)?;
                Ok(())
            })()
        })
    }
    /// # Safety
    /// As its callers.
    unsafe fn change(f: *mut Files, guest: *const c_char, act: fn(&[u8]) -> Outcome<()>) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe { (|| act(&known(f)?.path(text(guest)?, true)?))() })
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_mkdir(f: *mut Files, guest: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { change(f, guest, sys::make_directory) }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_rmdir(f: *mut Files, guest: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { change(f, guest, sys::remove_directory) }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_remove(f: *mut Files, guest: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { change(f, guest, sys::remove) }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_rename(f: *mut Files, from: *const c_char, to: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe {
            (|| {
                let files = known(f)?;
                sys::rename(&files.path(text(from)?, true)?, &files.path(text(to)?, true)?)
            })()
        })
    }
    /// # Safety
    /// See `fgo_boot_files_create`; one number at `error`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_move(f: *mut Files, from: *const c_char, to: *const c_char, flags: u32, error: *mut u32) -> c_int {
        // SAFETY: the caller's promise.
        unsafe {
            let result = match (known(f), text(from), text(to)) {
                (Ok(files), Ok(from), Ok(to)) if flags & !(REPLACE_EXISTING | WRITE_THROUGH) == 0 => files.move_file(from, to, flags),
                _ => Err(INVALID_PARAMETER),
            };
            *error = result.err().unwrap_or(0);
            if result.is_ok() { 0 } else { -1 }
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`; `size * count` bytes at `to`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_read(h: *mut OpenFile, to: *mut c_void, size: u64, count: u64) -> u64 {
        // SAFETY: the caller's promise.
        match unsafe { known(h) } {
            Ok(h) if whole(to, size, count) => unsafe { fread(to, size as usize, count as usize, h.native.as_ptr()) as u64 },
            _ => {
                sys::set_errno(EINVAL);
                0
            }
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`; `size * count` bytes at `from`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_write(h: *mut OpenFile, from: *const c_void, size: u64, count: u64) -> u64 {
        // SAFETY: the caller's promise.
        match unsafe { known(h) } {
            Ok(h) if whole(from, size, count) && h.writable => unsafe { fwrite(from, size as usize, count as usize, h.native.as_ptr()) as u64 },
            Ok(_) if whole(from, size, count) => {
                sys::set_errno(EACCES);
                0
            }
            _ => {
                sys::set_errno(EINVAL);
                0
            }
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_seek(h: *mut OpenFile, offset: i64, origin: u32) -> c_int {
        // SAFETY: the caller's promise.
        match unsafe { known(h) } {
            Ok(h) if origin <= 2 => unsafe { sys::seek(h.native.as_ptr(), offset, origin as c_int) },
            _ => answer(Err(EINVAL)),
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_tell(h: *mut OpenFile) -> i64 {
        // SAFETY: the caller's promise.
        match unsafe { known(h) } {
            Ok(h) => unsafe { sys::tell(h.native.as_ptr()) },
            Err(e) => answer(Err(e)).into(),
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_flush(h: *mut OpenFile) -> c_int {
        // SAFETY: the caller's promise.
        match unsafe { known(h) } {
            Ok(h) => unsafe { fflush(h.native.as_ptr()) },
            Err(e) => answer(Err(e)),
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`. The file is gone afterwards, unless it was transferred.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_close(h: *mut OpenFile) -> c_int {
        // SAFETY: the caller's promise; an owner outlives its files.
        unsafe {
            match known(h) {
                Ok(file) if file.transferred.get() => answer(Err(EBUSY)),
                Ok(file) if forget(&file.owner.as_ref().open, h) => fclose(Box::from_raw(h).native.as_ptr()),
                _ => answer(Err(EINVAL)),
            }
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_borrow_native_file(h: *mut OpenFile) -> *mut c_void {
        // SAFETY: the caller's promise.
        pointer(unsafe { known(h) }.map(|h| h.native.as_ptr()))
    }
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_transfer_native_file(h: *mut OpenFile) -> *mut c_void {
        // SAFETY: the caller's promise.
        pointer(unsafe { known(h) }.and_then(|h| if h.transferred.replace(true) { Err(EINVAL) } else { Ok(h.native.as_ptr()) }))
    }
    /// # Safety
    /// See `fgo_boot_files_create`. The file is gone afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_native_closed(h: *mut OpenFile) -> c_int {
        // SAFETY: the caller's promise; an owner outlives its files.
        unsafe {
            match known(h) {
                Ok(file) if file.transferred.get() && forget(&file.owner.as_ref().open, h) => {
                    drop(Box::from_raw(h));
                    0
                }
                _ => answer(Err(EINVAL)),
            }
        }
    }
    /// # Safety
    /// See `fgo_boot_files_create`; `native` is only compared.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_lookup_native_file(f: *mut Files, native: *const c_void) -> *mut OpenFile {
        // SAFETY: the caller's promise; the list holds live files only.
        pointer(unsafe {
            let found = known(f).ok().and_then(|files| files.open.borrow().iter().rev().copied().find(|h| std::ptr::eq(h.as_ref().native.as_ptr(), native)));
            found.map(NonNull::as_ptr).ok_or(EBADF)
        })
    }
    /// # Safety
    /// As its callers: one entry at `out`.
    unsafe fn next(h: &mut Find, out: *mut CEntry) -> Outcome<()> {
        // SAFETY: the caller's promise; an owner outlives its searches.
        unsafe {
            let e = h.owner.as_ref().next(h.root, &h.directory, &mut h.listing)?;
            let mut c = CEntry {
                name: [0; NAME_BYTES],
                bytes: e.bytes,
                attributes: e.attributes,
                zero: 0,
                created: e.created,
                accessed: e.accessed,
                modified: e.modified,
            };
            c.name[..e.name.len()].copy_from_slice(&e.name);
            out.write(c);
        }
        Ok(())
    }
    /// # Safety
    /// See `fgo_boot_files_create`; one entry at `out`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_find_first(f: *mut Files, pattern: *const c_char, out: *mut CEntry) -> *mut Find {
        // SAFETY: the caller's promise.
        pointer(unsafe {
            (|| {
                let (files, pattern) = (known(f)?, text(pattern)?);
                if out.is_null() {
                    return Err(EINVAL);
                }
                let (root, directory, listing) = files.search(pattern)?;
                let mut find = Find { owner: NonNull::from(files), root, directory, listing };
                if let Err(e) = next(&mut find, out) {
                    let _ = find.listing.close();
                    return Err(e);
                }
                let find = NonNull::from(Box::leak(Box::new(find)));
                files.finds.borrow_mut().push(find);
                Ok(find.as_ptr())
            })()
        })
    }
    /// # Safety
    /// See `fgo_boot_files_create`; one entry at `out`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_find_next(h: *mut Find, out: *mut CEntry) -> c_int {
        if h.is_null() || out.is_null() {
            return answer(Err(EINVAL));
        }
        // SAFETY: checked; one operation at a time, so this is the only reference.
        answer(unsafe { next(&mut *h, out) })
    }
    /// # Safety
    /// See `fgo_boot_files_create`. The search is gone afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_find_close(h: *mut Find) -> c_int {
        // SAFETY: the caller's promise; an owner outlives its searches.
        answer(unsafe { if h.is_null() || !forget(&(*h).owner.as_ref().finds, h) { Err(EINVAL) } else { Box::from_raw(h).listing.close() } })
    }
    /// # Safety
    /// See `fgo_boot_files_create`; `capacity` bytes at `out`, or null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_app_directory(f: *mut Files, out: *mut c_char, capacity: u64, required: *mut u64) -> c_int {
        // SAFETY: the caller's promise; the text and its NUL fit.
        answer(unsafe {
            (|| {
                let files = known(f)?;
                if required.is_null() || capacity > i32::MAX as u64 {
                    return Err(EINVAL);
                }
                let bytes = files.alias.len() as u64 + 1;
                *required = bytes;
                if out.is_null() || capacity < bytes {
                    return Err(ERANGE);
                }
                out.cast::<u8>().copy_from_nonoverlapping(files.alias.as_ptr(), files.alias.len());
                *out.add(files.alias.len()) = 0;
                Ok(())
            })()
        })
    }

    /* A mounted game archive (`game_archive.h`) exists on consoles only: here no file is an archived one. */
    /// # Safety
    /// See `fgo_boot_files_create`.
    #[cfg(unix)]
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_files_open_archived(f: *mut Files, guest: *const c_char, mode: *const c_char, token: *mut isize) -> c_int {
        // SAFETY: the caller's promise.
        answer(unsafe {
            (|| {
                let (files, guest, mode) = (known(f)?, text(guest)?, text(mode)?);
                let token = token.as_mut().filter(|_| mode.starts_with(b"r") && !mode.contains(&b'+')).ok_or(EINVAL)?;
                *token = -1;
                files.path(guest, false).and(Err(ENOENT))
            })()
        })
    }
    #[cfg(unix)]
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_boot_files_archived_read(_: isize, _: *mut c_void, _: usize) -> i64 {
        answer(Err(EBADF)).into()
    }
    #[cfg(unix)]
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_boot_files_archived_seek(_: isize, _: i64, _: c_int) -> i64 {
        answer(Err(EBADF)).into()
    }
    #[cfg(unix)]
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_boot_files_archived_close(_: isize) -> c_int {
        answer(Err(EBADF))
    }
}
