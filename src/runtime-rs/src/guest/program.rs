//! The game's program file in memory, on Windows (contract: `src/guest/host_image.h`): mapped at the address it was made for, as
//! data. Nothing in it can be executed: the game's code is the translated one, and this is where its constants, its tables
//! and its variables are. Also the tables of the translated functions and imports, and where a run may write.
//!
//! Linux keeps `host_image_posix.c`: its rules for paths are others.
use super::regions::committed;
use crate::{Status, host::own_games};
use std::{
    ffi::{CStr, OsString, c_char, c_void},
    fs::File,
    io::{self, Read, Seek, SeekFrom},
    os::windows::ffi::OsStringExt,
    ptr::null_mut,
    sync::atomic::{AtomicBool, Ordering},
};

const BASE: u64 = 0x1_4000_0000;
const BYTES: usize = 0x203_9000;
/// The one version of the game that the translation was made from: when it was linked.
const MADE: u32 = 1_707_454_238;
const HEADERS: usize = 0x1000;
const MAX_SECTIONS: usize = 16;
const PAGE_BITS: u32 = 12;
const PATH: usize = 4096;

/* what a page of the image holds: the numbers of the translated code (`zlib_instr.h`) */
const TEXT: u8 = 1;
const CONSTANTS: u8 = 2;
const DATA: u8 = 3;
const ZEROS: u8 = 4;

/// `fgo_guest_host_section`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Section {
    name: [u8; 9],
    zero: [u8; 3],
    place: u32,
    memory_bytes: u32,
    file_place: u32,
    file_bytes: u32,
}
impl Section {
    fn name(&self) -> &[u8] {
        self.name.split(|c| *c == 0).next().unwrap_or_default()
    }
    fn span(&self) -> u32 {
        self.memory_bytes.max(self.file_bytes)
    }
    fn is_data(&self) -> bool {
        self.name() == b".data"
    }
    fn kind(&self) -> u8 {
        match self.name() {
            b".text" => TEXT,
            b".data" => DATA,
            _ => CONSTANTS,
        }
    }
}
/// `fgo_guest_host_image`
#[repr(C)]
pub struct Image {
    memory: *mut u8,
    /// What each page holds: from C's `malloc`, as before.
    kinds: *mut u8,
    sections: [Section; MAX_SECTIONS],
    section_count: u32,
    headers_mapped: u32,
    data_writable: u32,
    zero: u32,
    file_bytes: u64,
    base: u64,
    bytes: u64,
}

mod system {
    use std::ffi::c_void;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        pub fn VirtualAlloc(at: *mut c_void, bytes: usize, kind: u32, protection: u32) -> *mut c_void;
        pub fn VirtualFree(at: *mut c_void, bytes: usize, kind: u32) -> i32;
        pub fn VirtualProtect(at: *mut c_void, bytes: usize, protection: u32, before: *mut u32) -> i32;
        pub fn GetFullPathNameW(path: *const u16, size: u32, full: *mut u16, name: *mut *mut u16) -> u32;
        pub fn GetFileAttributesW(path: *const u16) -> u32;
    }
    pub const COMMIT: u32 = 0x1000;
    pub const RESERVE: u32 = 0x2000;
    pub const RESERVE_AND_COMMIT: u32 = 0x3000;
    pub const RELEASE: u32 = 0x8000;
    pub const NO_ACCESS: u32 = 1;
    pub const READ_ONLY: u32 = 2;
    pub const READ_WRITE: u32 = 4;
    /// `PAGE_EXECUTE` and the three with more rights.
    pub const EXECUTE: u32 = 0xf0;
    pub const NO_ATTRIBUTES: u32 = u32::MAX;
    pub const DIRECTORY: u32 = 0x10;
    /// A link to another place.
    pub const REPARSE_POINT: u32 = 0x400;
    pub const FILE_NOT_FOUND: i32 = 2;
}

fn word(b: &[u8], at: usize) -> u32 {
    u16::from_le_bytes([b[at], b[at + 1]]).into()
}
fn number(b: &[u8], at: usize) -> u32 {
    word(b, at) | word(b, at + 2) << 16
}

/* ---- the program file */

/// Its sections, if it is the file that the translation was made from; `length`: of the whole file.
fn sections(h: &[u8; HEADERS], length: u64, headers: bool) -> Option<([Section; MAX_SECTIONS], usize)> {
    let start = number(h, 0x3c) as usize;
    if &h[..2] != b"MZ" || start > HEADERS - 24 || h[start..start + 4] != *b"PE\0\0" {
        return None;
    }
    let (file, options) = (start + 4, start + 24);
    let (count, options_bytes) = (word(h, file + 2) as usize, word(h, file + 16) as usize);
    let table = options + options_bytes;
    let good = word(h, file) == 0x8664
        && (1..=MAX_SECTIONS).contains(&count)
        && options_bytes >= 112
        && table + 40 * count <= HEADERS
        && word(h, options) == 0x20b
        && [number(h, options + 24), number(h, options + 28)] == [BASE as u32, (BASE >> 32) as u32]
        && number(h, options + 56) as usize == BYTES
        && number(h, file + 4) == MADE;
    if !good {
        return None;
    }
    let mut sections = [Section::default(); MAX_SECTIONS];
    for (i, h) in h[table..].as_chunks::<40>().0.iter().take(count).enumerate() {
        let mut s = Section { memory_bytes: number(h, 8), place: number(h, 12), file_bytes: number(h, 16), file_place: number(h, 20), ..Section::default() };
        s.name[..8].copy_from_slice(&h[..8]);
        if !s.name().iter().all(|c| c.is_ascii_alphanumeric() || b"._".contains(c)) {
            return None;
        }
        let range = |s: &Section| (u64::from(s.place), u64::from(s.place) + u64::from(s.span()));
        let (begin, end) = range(&s);
        let apart = sections[..i].iter().map(range).all(|(b, e)| end <= b || e <= begin);
        if begin == end || end > BYTES as u64 || u64::from(s.file_place) + u64::from(s.file_bytes) > length || headers && begin < HEADERS as u64 || !apart {
            return None;
        }
        sections[i] = s;
    }
    Some((sections, count))
}
/// The program's place is reserved, and still empty.
static HELD: AtomicBool = AtomicBool::new(false);
/// Reserves the program's place before anything else of the process can settle there.
pub(super) fn hold() -> bool {
    // SAFETY: only an address range is asked for, and it is nobody's yet if it is given.
    HELD.load(Ordering::SeqCst) || {
        let held = !unsafe { system::VirtualAlloc(BASE as *mut c_void, BYTES, system::RESERVE, system::NO_ACCESS) }.is_null();
        HELD.store(held, Ordering::SeqCst);
        held
    }
}
/// What has been taken stays in `image` if this fails: `release` gives it back.
fn map(image: &mut Image, path: &[u8], headers: bool, writable_data: bool) -> Result<(), Status> {
    let io = |_: io::Error| Status::IoError;
    let mut file = File::open(OsString::from_wide(&image_path(path)?)).map_err(io)?;
    let length = file.metadata().map_err(io)?.len();
    let mut h = [0; HEADERS];
    file.read_exact(&mut h).map_err(|_| Status::Invalid)?;
    let (sections, count) = sections(&h, length, headers).ok_or(Status::Invalid)?;
    (image.sections, image.section_count) = (sections, count as u32);
    let how = if HELD.swap(false, Ordering::SeqCst) { system::COMMIT } else { system::RESERVE_AND_COMMIT };
    // SAFETY: new memory at the program's own address (what `hold` kept, if it did), or none.
    image.memory = unsafe { system::VirtualAlloc(BASE as *mut c_void, BYTES, how, system::READ_WRITE) }.cast();
    if image.memory as u64 != BASE {
        return Err(Status::Unavailable);
    }
    (image.base, image.bytes) = (BASE, BYTES as u64);
    let pages = BYTES >> PAGE_BITS;
    // SAFETY: C's function.
    image.kinds = unsafe { ffi::malloc(pages) }.cast();
    if image.kinds.is_null() {
        return Err(Status::Unavailable);
    }
    // SAFETY: both are new, that long, and nobody else knows them yet; `kinds` is written before it is read.
    let (memory, kinds) = unsafe {
        image.kinds.write_bytes(CONSTANTS, pages);
        (std::slice::from_raw_parts_mut(image.memory, BYTES), std::slice::from_raw_parts_mut(image.kinds, pages))
    };
    if headers {
        memory[..HEADERS].copy_from_slice(&h);
        image.headers_mapped = 1;
    }
    for s in &sections[..count] {
        let place = s.place as usize;
        file.seek(SeekFrom::Start(s.file_place.into())).map_err(io)?;
        file.read_exact(&mut memory[place..place + s.file_bytes as usize]).map_err(io)?;
        image.file_bytes += u64::from(s.file_bytes);
        let page_of = |at: u32| (at >> PAGE_BITS) as usize;
        for (page, kind) in kinds.iter_mut().enumerate().take(page_of(s.place + s.span() - 1) + 1).skip(page_of(s.place)) {
            let past_file = page << PAGE_BITS >= place + s.file_bytes as usize;
            *kind = if s.is_data() && past_file { ZEROS } else { s.kind() };
        }
    }
    protect(image.memory, BYTES, system::READ_ONLY)?;
    if writable_data {
        for s in sections[..count].iter().filter(|s| s.is_data()) {
            protect(memory[s.place as usize..].as_mut_ptr(), s.span() as usize, system::READ_WRITE)?;
        }
        image.data_writable = 1;
    }
    Ok(())
}
fn protect(at: *mut u8, bytes: usize, protection: u32) -> Result<(), Status> {
    let mut before = 0;
    // SAFETY: pages of our image; the game has none of them yet.
    let done = unsafe { system::VirtualProtect(at.cast(), bytes, protection, &mut before) } != 0;
    if done { Ok(()) } else { Err(Status::IoError) }
}
/// Whether all of the image can only be read, and whether none of it can be executed.
fn protections(image: &Image) -> Option<(bool, bool)> {
    let mut at = image.memory as u64;
    let end = at + image.bytes;
    let (mut only_read, mut no_code) = (true, true);
    while at < end {
        let (region, allocation, protection) = committed(at)?;
        if allocation != image.memory as u64 {
            return None;
        }
        only_read &= protection == system::READ_ONLY;
        no_code &= protection & system::EXECUTE == 0;
        at = region.end;
    }
    Some((only_read, no_code))
}

/* ---- paths */

/// A whole path with a drive, without `..`, and of no stream of a file; without the 0 at its end.
fn full(path: &[u8]) -> Result<Vec<u16>, Status> {
    let text = std::str::from_utf8(path).map_err(|_| Status::Invalid)?;
    let drive = matches!(path, [d, b':', b'/' | b'\\', ..] if d.is_ascii_alphabetic());
    if !drive || path.len() >= PATH {
        return Err(Status::Invalid);
    }
    let wide: Vec<u16> = text.encode_utf16().chain([0]).collect();
    let mut full = vec![0; PATH];
    // SAFETY: a text with its 0, and room for as much as is said.
    let n = unsafe { system::GetFullPathNameW(wide.as_ptr(), PATH as u32, full.as_mut_ptr(), null_mut()) } as usize;
    if n == 0 || n >= PATH {
        return Err(Status::Invalid);
    }
    full.truncate(n);
    full.iter_mut().filter(|c| **c == u16::from(b'/')).for_each(|c| *c = SEPARATOR);
    if full.iter().skip(2).any(|c| *c == u16::from(b':')) {
        return Err(Status::Invalid);
    }
    Ok(full)
}
const SEPARATOR: u16 = b'\\' as u16;
fn below(path: &[u16], root: &[u16]) -> bool {
    let lower = |c: &u16| u8::try_from(*c).map_or(*c, |c| c.to_ascii_lowercase().into());
    path.len() >= root.len() && path.iter().zip(root).all(|(a, b)| lower(a) == lower(b)) && matches!(path.get(root.len()), None | Some(&SEPARATOR))
}
/// Refuses a path with a link in it: it could lead out of the place that was checked. The last part is a directory or a
/// file; `may_be_new`: or nothing yet.
fn without_links(path: &[u16], directory: bool, may_be_new: bool) -> Result<(), Status> {
    let ends = (3..=path.len()).filter(|i| path.get(*i).is_none_or(|c| *c == SEPARATOR));
    for end in ends {
        let part: Vec<u16> = path[..end].iter().copied().chain([0]).collect();
        // SAFETY: a text with its 0.
        let attributes = unsafe { system::GetFileAttributesW(part.as_ptr()) };
        let last = end == path.len();
        if attributes == system::NO_ATTRIBUTES {
            let new = io::Error::last_os_error().raw_os_error() == Some(system::FILE_NOT_FOUND);
            return if last && may_be_new && new { Ok(()) } else { Err(Status::IoError) };
        }
        let is_directory = attributes & system::DIRECTORY != 0;
        if attributes & system::REPARSE_POINT != 0 || is_directory != (!last || directory) {
            return Err(Status::Invalid);
        }
    }
    Ok(())
}
/// A player's game is where the player put it. In the developer's own game directory only the work copy is run, never the
/// reference one.
fn image_path(path: &[u8]) -> Result<Vec<u16>, Status> {
    let path = full(path)?;
    let within = |part| own_games(part).is_some_and(|root| below(&path, &root.encode_utf16().collect::<Vec<_>>()));
    if within("") && !within("/fgo-arcade/work") {
        return Err(Status::Invalid);
    }
    without_links(&path, false, false)?;
    Ok(path)
}
/// Where runs may write: `<root>/build/<phase>`, the root being `FGO_OUTPUT_ROOT` or, for a build in its own checkout, that.
fn output_path(path: Option<&[u8]>, phase: &str, directory: bool) -> Result<Vec<u16>, Status> {
    let base = match std::env::var_os("FGO_OUTPUT_ROOT") {
        Some(root) if !root.is_empty() => root.to_string_lossy().into_owned(),
        _ => env!("CARGO_MANIFEST_DIR").replace('\\', "/").trim_end_matches("/src/runtime-rs").to_owned(),
    };
    let expected = format!("{base}/build/{phase}");
    let shown = path.map_or("(null)".into(), String::from_utf8_lossy);
    let refused = |operation: &str, status: Status| {
        let error = if status == Status::IoError { io::Error::last_os_error().raw_os_error().unwrap_or(0) } else { 0 };
        eprintln!(
            "portable.guest_create function=fgo_guest_host_output_path operation={operation} status={} native_error={error} phase={phase} output_root=\"{base}\" expected=\"{expected}\" actual=\"{shown}\"",
            status as u32
        );
        status
    };
    let root = full(expected.as_bytes()).map_err(|s| refused("root", s))?;
    let wide = path.ok_or(Status::Invalid).and_then(full).map_err(|s| refused("absolute-path", s))?;
    if !below(&wide, &root) {
        return Err(refused("containment", Status::Invalid));
    }
    without_links(&wide, directory, !directory).map_err(|s| refused("components", s))?;
    Ok(wide)
}

/* ---- the tables of the translated code */

/// `fgo_guest_host_function`: in order of `place`.
#[repr(C)]
pub struct Function {
    place: u32,
    zero: u32,
    name: *const c_char,
}
/// `fgo_guest_host_import`
#[repr(C)]
pub struct Import {
    slot: u32,
    zero: u32,
    library: *const c_char,
    name: *const c_char,
}
/// The place of the only one that fits; a table with a missing name, or with two that fit, is no good.
fn only<T>(table: &[T], whole: impl Fn(&T) -> bool, fits: impl Fn(&T) -> bool) -> Result<u32, Status> {
    let mut found = None;
    for (i, entry) in table.iter().enumerate() {
        if !whole(entry) {
            return Err(Status::Invalid);
        }
        if fits(entry) && found.replace(i as u32).is_some() {
            return Err(Status::Invalid);
        }
    }
    found.ok_or(Status::Unavailable)
}

/// One life of the game for each process: the translated code keeps counters that nobody sets back.
static LIFE: AtomicBool = AtomicBool::new(false);

/// The C functions of `host_image.h`.
///
/// # Safety
/// As the header says: texts end with 0, a table has as many entries as is said, an image is all 0 or this module's.
mod ffi {
    use super::*;

    unsafe extern "C" {
        pub(super) fn malloc(bytes: usize) -> *mut c_void;
        fn free(block: *mut c_void);
    }
    unsafe fn bytes<'a>(text: *const c_char) -> Option<&'a [u8]> {
        // SAFETY: see the module.
        (!text.is_null()).then(|| unsafe { CStr::from_ptr(text) }.to_bytes())
    }
    unsafe fn table<'a, T>(table: *const T, count: u32) -> Option<&'a [T]> {
        // SAFETY: see the module.
        (!table.is_null()).then(|| unsafe { std::slice::from_raw_parts(table, count as usize) })
    }
    unsafe fn give(index: *mut u32, found: Result<u32, Status>) -> Status {
        match found {
            // SAFETY: the caller has checked it.
            Ok(i) => unsafe { index.write(i) },
            Err(status) => return status,
        }
        Status::Ok
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_function_index(functions: *const Function, count: u32, base: u64, address: u64, index: *mut u32) -> Status {
        // SAFETY: see the module.
        let (Some(functions), false) = (unsafe { table(functions, count) }, index.is_null()) else {
            return Status::Invalid;
        };
        let place = address.checked_sub(base).and_then(|p| u32::try_from(p).ok());
        let found = place.and_then(|p| functions.binary_search_by_key(&p, |f| f.place).ok());
        // SAFETY: not null.
        unsafe { give(index, found.map(|i| i as u32).ok_or(Status::Unavailable)) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_symbol_index(functions: *const Function, count: u32, name: *const c_char, index: *mut u32) -> Status {
        // SAFETY: see the module.
        let (Some(functions), Some(name), false) = (unsafe { (table(functions, count), bytes(name), index.is_null()) }) else {
            return Status::Invalid;
        };
        // SAFETY: see the module.
        let found = only(functions, |f| !f.name.is_null(), |f| unsafe { bytes(f.name) } == Some(name));
        // SAFETY: not null.
        unsafe { give(index, found) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_import_index(
        imports: *const Import,
        count: u32,
        slot: u32,
        library: *const c_char,
        name: *const c_char,
        index: *mut u32,
    ) -> Status {
        // SAFETY: see the module.
        let (Some(imports), library, name) = (unsafe { (table(imports, count), bytes(library), bytes(name)) }) else {
            return Status::Invalid;
        };
        if library.is_none() || name.is_none() || index.is_null() {
            return Status::Invalid;
        }
        // SAFETY: see the module.
        let fits = |i: &Import| i.slot == slot && unsafe { (bytes(i.library), bytes(i.name)) } == (library, name);
        let found = only(imports, |i| !i.library.is_null() && !i.name.is_null(), fits);
        // SAFETY: not null.
        unsafe { give(index, found) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_map(image: *mut Image, path: *const c_char, headers: u32, writable_data: u32) -> Status {
        // SAFETY: see the module.
        let (Some(image), path) = (unsafe { (image.as_mut(), bytes(path)) }) else { return Status::Invalid };
        if !image.memory.is_null() || !image.kinds.is_null() || headers > 1 || writable_data > 1 {
            return Status::Invalid;
        }
        path.ok_or(Status::Invalid).and_then(|path| map(image, path, headers != 0, writable_data != 0)).into()
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_host_hold() -> Status {
        if hold() { Status::Ok } else { Status::Unavailable }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_unmap(image: *mut Image) -> Status {
        // SAFETY: see the module.
        let Some(image) = (unsafe { image.as_mut() }) else { return Status::Invalid };
        // SAFETY: what `map` took, and nobody uses it any more.
        unsafe {
            if !image.memory.is_null() && system::VirtualFree(image.memory.cast(), 0, system::RELEASE) == 0 {
                return Status::IoError;
            }
            free(image.kinds.cast());
            *image = std::mem::zeroed();
        }
        Status::Ok
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_protection(image: *const Image, only_read: *mut u32, no_code: *mut u32) {
        // SAFETY: see the module.
        let (Some(only_read), Some(no_code)) = (unsafe { (only_read.as_mut(), no_code.as_mut()) }) else { return };
        // SAFETY: the same.
        let image = unsafe { image.as_ref() }.filter(|i| !i.memory.is_null());
        let (r, c) = image.and_then(protections).unwrap_or_default();
        (*only_read, *no_code) = (r.into(), c.into());
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_stack_allocate(memory: *mut *mut u8, bytes: u64) -> Status {
        // SAFETY: see the module.
        let Some(memory) = (unsafe { memory.as_mut() }).filter(|m| m.is_null() && bytes != 0) else { return Status::Invalid };
        // SAFETY: new memory, or none.
        *memory = unsafe { system::VirtualAlloc(null_mut(), bytes as usize, system::RESERVE_AND_COMMIT, system::READ_WRITE) }.cast();
        if memory.is_null() { Status::Unavailable } else { Status::Ok }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_stack_release(memory: *mut *mut u8) -> Status {
        // SAFETY: see the module.
        let Some(memory) = (unsafe { memory.as_mut() }) else { return Status::Invalid };
        // SAFETY: from the function above, and nobody uses it any more.
        if !memory.is_null() && unsafe { system::VirtualFree(memory.cast(), 0, system::RELEASE) } == 0 {
            return Status::IoError;
        }
        *memory = null_mut();
        Status::Ok
    }
    /// `wide` has room for 4096; it is written only when the path is good.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_host_output_path(path: *const c_char, wide: *mut u16, phase: *const c_char, directory: u32) -> Status {
        // SAFETY: see the module.
        let (path, phase) = unsafe { (bytes(path), bytes(phase)) };
        let phases = ["p2", "p3", "p4", "boot-p2"];
        let Some(phase) = phases.into_iter().find(|p| Some(p.as_bytes()) == phase && directory <= 1) else {
            return Status::Invalid;
        };
        match output_path(path, phase, directory != 0) {
            // SAFETY: `full` gives fewer than 4096.
            Ok(p) => unsafe {
                wide.copy_from_nonoverlapping(p.as_ptr(), p.len());
                wide.add(p.len()).write(0);
                Status::Ok
            },
            Err(status) => status,
        }
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_host_lifecycle_claim() -> Status {
        if LIFE.swap(true, Ordering::Acquire) { Status::Unavailable } else { Status::Ok }
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_guest_host_lifecycle_creation_failed() {
        LIFE.store(false, Ordering::Release)
    }
}
