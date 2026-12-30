//! The translated game: a library of its own, made on the player's machine from their own copy (`game_module.h`, which has the
//! layouts; `docs/RECOMPILE.md`). It is loaded once and stays until the process ends.
use std::{
    ffi::{CStr, c_char, c_void},
    path::PathBuf,
    ptr::null,
    sync::OnceLock,
};

/// `FGO_GAME_MODULE_ABI`.
const ABI: u32 = 1;
const OPEN: &CStr = c"fgo_game_module_open";
#[cfg(windows)]
const FILE: &str = "fgo-game.dll";
#[cfg(not(windows))]
const FILE: &str = "libfgo-game.so";

/// `fgo_game_module`. What it points at is the library's.
#[repr(C)]
pub struct GameModule {
    abi: u32,
    bytes: u32,
    cpu_bytes: u32,
    function_count: u32,
    functions: *mut c_void,
    promoted_count: u32,
    promoted: *const c_void,
    entry_lean: *mut *const u8,
    calls_noted: *mut i32,
    image_sha256: *const c_char,
}
type Open = unsafe extern "C" fn(host: *const c_void) -> *const GameModule;

struct Loaded(*const GameModule);
// SAFETY: the description never moves; the runtime changes what it points at before any of the game's threads runs.
unsafe impl Send for Loaded {}
unsafe impl Sync for Loaded {}
static MODULE: OnceLock<Loaded> = OnceLock::new();

/// The library that `FGO_GAME_CODE` names, else the one beside the program.
fn path() -> PathBuf {
    match std::env::var_os("FGO_GAME_CODE") {
        Some(given) if !given.is_empty() => given.into(),
        _ => std::env::current_exe().unwrap_or_default().with_file_name(FILE),
    }
}

#[cfg(windows)]
fn symbol(path: PathBuf) -> Result<*mut c_void, String> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryExW(name: *const u16, file: *mut c_void, flags: u32) -> *mut c_void;
        fn GetProcAddress(library: *mut c_void, name: *const c_char) -> *mut c_void;
    }
    /// What the library itself needs is looked for beside it.
    const ALTERED_SEARCH_PATH: u32 = 8;
    let name: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
    // SAFETY: both names end with a zero.
    unsafe {
        let library = LoadLibraryExW(name.as_ptr(), std::ptr::null_mut(), ALTERED_SEARCH_PATH);
        if library.is_null() {
            let error = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
            return Err(format!("cannot be loaded (error {error})"));
        }
        Ok(GetProcAddress(library, OPEN.as_ptr()))
    }
}
/// The console loads no libraries: the translated game is linked into the program.
#[cfg(fgo_ps5)]
fn symbol(_: PathBuf) -> Result<*mut c_void, String> {
    unsafe extern "C" {
        fn fgo_game_module_open(host: *const c_void) -> *const GameModule;
    }
    Ok(fgo_game_module_open as Open as *mut c_void)
}
#[cfg(not(any(windows, fgo_ps5)))]
fn symbol(path: PathBuf) -> Result<*mut c_void, String> {
    use std::{
        ffi::{CString, c_int},
        os::unix::ffi::OsStrExt,
    };
    unsafe extern "C" {
        fn dlopen(name: *const c_char, flags: c_int) -> *mut c_void;
        fn dlsym(library: *mut c_void, name: *const c_char) -> *mut c_void;
        fn dlerror() -> *const c_char;
    }
    /// All of it at once, and its names for nobody else (that is 0 on Linux).
    const NOW: c_int = 2;
    let name = CString::new(path.as_os_str().as_bytes()).map_err(|_| "has a name that is none".to_string())?;
    // SAFETY: both names end with a zero; the text of the error is there until the next call.
    unsafe {
        let library = dlopen(name.as_ptr(), NOW);
        if library.is_null() {
            let error = dlerror();
            let text = if error.is_null() { "no reason given".into() } else { CStr::from_ptr(error).to_string_lossy() };
            return Err(format!("cannot be loaded: {text}"));
        }
        Ok(dlsym(library, OPEN.as_ptr()))
    }
}

/// # Safety
/// `host`: a `fgo_game_host` that stays.
unsafe fn load(host: *const c_void) -> Result<Loaded, String> {
    let open = symbol(path())?;
    if open.is_null() {
        return Err("is not a translated game".into());
    }
    // SAFETY: the library is made with this function, of this type (game_module_glue.c); it gives null or a description, of
    // which the first two numbers are the same in every version.
    unsafe {
        let open: Open = std::mem::transmute(open);
        let module = open(host);
        let fits = !module.is_null()
            && (*module).abi == ABI
            && (*module).bytes as usize == size_of::<GameModule>()
            && (*module).function_count != 0;
        if fits { Ok(Loaded(module)) } else { Err("was made for another version of the program: prepare the game again".into()) }
    }
}

/// Null, with a line on stderr, when there is no library or it was made for another runtime.
///
/// # Safety
/// `host`: a `fgo_game_host` that stays.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_game_module_load(host: *const c_void) -> *const GameModule {
    if MODULE.get().is_none() {
        // SAFETY: the caller's.
        match unsafe { load(host) } {
            Ok(module) => _ = MODULE.set(module),
            Err(error) => eprintln!("portable.game_module the translated game {error}"),
        }
    }
    fgo_game_module_loaded()
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_game_module_loaded() -> *const GameModule {
    MODULE.get().map_or(null(), |module| module.0)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn layout_is_the_headers() {
        assert_eq!(size_of::<GameModule>(), 64);
        assert_eq!(std::mem::offset_of!(GameModule, functions), 16);
        assert_eq!(std::mem::offset_of!(GameModule, entry_lean), 40);
        assert_eq!(std::mem::offset_of!(GameModule, image_sha256), 56);
    }
    #[test]
    fn a_library_that_is_not_there_or_not_a_game() {
        assert!(symbol("no-such-directory/no-such-game".into()).unwrap_err().starts_with("cannot be loaded"));
        #[cfg(windows)]
        assert!(symbol("kernel32.dll".into()).unwrap().is_null());
        #[cfg(target_os = "linux")]
        assert!(symbol("libc.so.6".into()).unwrap().is_null());
    }
}
