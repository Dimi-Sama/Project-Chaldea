//! Which functions of the system the game's calls may reach as they are, and by which way their arguments go; the handles of
//! the modules that the game asks for; the variables of the game's own environment (contract:
//! `src/guest/boot/executor/guest_binding.h`).
use std::{
    ffi::{CStr, CString, c_char},
    sync::{Mutex, PoisonError},
};

/// `FGO_BINDING_*`: how the arguments and the result go.
#[repr(u32)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Kind {
    None,
    Integers,
    FloatOfFloat,
    FloatOfTwo,
    DoubleOfDouble,
    DoubleOfTwo,
    DoubleOfIntegers,
    ObjectAndDouble,
    ObjectAndFloat,
}
/// Process-local functions: they take no address of the game's code and reach no file, device or network.
#[rustfmt::skip]
const LISTS: [(Kind, &[&str]); 6] = [
    (
        Kind::Integers,
        &[
            // C runtime: strings, characters, conversion, memory
            "strcmp", "strcpy", "strcpy_s", "strcspn", "strncat", "strncmp", "strncpy", "strncpy_s", "strpbrk", "tolower",
            "toupper", "strcoll", "isalnum", "isalpha", "iscntrl", "isdigit", "islower", "isprint", "ispunct", "isspace",
            "isupper", "isxdigit", "wcslen", "wcsncmp", "wcsncpy_s", "wcsnlen", "strchr", "strrchr", "strstr", "wcsrchr",
            "wcsstr", "atoi", "strtol", "strtoul", "wcstoull", "calloc", "realloc", "_aligned_malloc", "_aligned_free",
            "_set_new_mode", "_get_heap_handle", "abs", "labs", "llabs", "rand", "srand", "_byteswap_uint64", "_byteswap_ulong",
            "_byteswap_ushort", "__stdio_common_vsprintf", "__stdio_common_vsprintf_s", "__stdio_common_vsscanf",
            "__stdio_common_vswprintf", "__stdio_common_vswprintf_s", "_errno", "strerror", "strerror_s", "_controlfp_s",
            "_configthreadlocale", "setlocale", "localeconv", "_set_fmode", "__p__commode", "_time64", "_localtime64",
            "_localtime64_s", "_gmtime64", "_gmtime64_s", "_mktime64", "clock", "strftime", "ftell", "fflush", "feof", "ferror",
            "fgetc", "fgets", "fputc", "fputs", "getc", "ungetc", "rewind", "setvbuf", "clearerr", "fgetpos", "fsetpos",
            "_findnext64", "_findclose", "_lock_file", "_unlock_file", "_get_stream_buffer_pointers", "fread_s",
            "__acrt_iob_func", "__stdio_common_vfprintf", "__stdio_common_vfscanf", "__std_type_info_compare",
            "__std_type_info_name", "__std_type_info_destroy_list", "__RTDynamicCast", "__RTtypeid",
            // process-local system services: identity, clocks, locks on guest memory, kernel objects without a name
            "GetCurrentProcessId", "GetCurrentThreadId", "GetCurrentThread", "GetCurrentProcess", "GetCurrentProcessorNumber",
            "GetSystemTimeAsFileTime", "GetTickCount", "QueryPerformanceCounter", "QueryPerformanceFrequency", "GetLastError",
            "IsDebuggerPresent", "IsProcessorFeaturePresent", "GetSystemInfo", "GetVersion", "InitializeSListHead",
            "InitializeSRWLock", "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive", "MultiByteToWideChar",
            "WideCharToMultiByte", "lstrlenA", "lstrlenW", "MulDiv", "SwitchToThread", "Sleep", "HeapSetInformation",
            "HeapQueryInformation", "SetEvent", "ResetEvent", "WaitForSingleObject", "WaitForSingleObjectEx",
            "WaitForMultipleObjects", "SetThreadPriority", "SetThreadIdealProcessor", "MapViewOfFile", "UnmapViewOfFile",
            "ReleaseMutex", "LocalFree", "FormatMessageA",
            // security descriptors for the kernel objects above: account lookup and structure builders, nothing is changed on the host
            "GetUserNameW", "LookupAccountNameW", "InitializeSecurityDescriptor", "SetSecurityDescriptorDacl",
            "SetSecurityDescriptorOwner", "InitializeAcl", "AddAccessAllowedAce", "GetLengthSid",
            // C++ runtime library: mutex, condition variable, thread bookkeeping, clocks (objects live in guest memory)
            "_Mtx_init_in_situ", "_Mtx_destroy_in_situ", "_Mtx_lock", "_Mtx_unlock", "_Mtx_trylock", "_Mtx_current_owns",
            "_Cnd_init_in_situ", "_Cnd_destroy_in_situ", "_Cnd_wait", "_Cnd_signal", "_Cnd_broadcast", "_Cnd_timedwait",
            "_Thrd_id", "_Thrd_join", "_Thrd_detach", "_Thrd_yield", "_Thrd_sleep", "_Thrd_hardware_concurrency",
            "_Xtime_get_ticks", "_Query_perf_counter", "_Query_perf_frequency", "xtime_get",
        ],
    ),
    (
        Kind::FloatOfFloat,
        &[
            "acosf", "asinf", "atanf", "ceilf", "cosf", "expf", "exp2f", "floorf", "log10f", "log2f", "logf", "roundf", "sinf",
            "sqrtf", "tanf", "truncf",
        ],
    ),
    (
        Kind::FloatOfTwo,
        &[
            "atan2f", "copysignf", "fmaxf", "fmodf", "powf", "nextafterf",
        ],
    ),
    (
        Kind::DoubleOfDouble,
        &[
            "acos", "asin", "atan", "ceil", "cos", "cosh", "exp", "fabs", "floor", "log", "log10", "sin", "sinh", "sqrt", "tan",
            "tanh",
        ],
    ),
    (
        Kind::DoubleOfTwo,
        &[
            "atan2", "fmod", "pow", "nextafter",
        ],
    ),
    (
        Kind::DoubleOfIntegers,
        &[
            "strtod", "_difftime64",
        ],
    ),
];
/// The C++ library's stream and locale members: on Windows the library itself can serve them on the game's objects, because it
/// defines their layout.
const CLASSES: [&str; 17] = [
    "basic_ios@",
    "basic_ostream@",
    "basic_istream@",
    "basic_iostream@",
    "basic_streambuf@",
    "ios_base@",
    "locale@",
    "codecvt@",
    "codecvt_base@",
    "ctype@",
    "_Lockit@",
    "?setw@std@@",
    "?_BADOFF@std@@",
    "_Locinfo@",
    "ctype_base@",
    "?_Getctype@",
    "?_Getcvt@",
];
/// What throws, starts threads, opens files or belongs to the concurrency runtime.
const NEVER: [&str; 9] = ["?_X", "?_Throw", "_Thrd_start", "Concurrency", "ExceptionPtr", "?_Fiopen", "_Random_device", "?uncaught_exception", "?_Rethrow"];

pub fn kind(name: &str, cpp: bool) -> Kind {
    let listed = LISTS.iter().find(|(_, names)| names.contains(&name)).map(|(kind, _)| *kind);
    listed.unwrap_or_else(|| if cpp { member(name) } else { Kind::None })
}
fn member(name: &str) -> Kind {
    let has = |parts: &[&str]| parts.iter().any(|part| name.contains(part));
    if has(&NEVER) || !has(&CLASSES) {
        return Kind::None;
    }
    // operator<<(float), (double) and (long double)
    match name.strip_prefix("??6?$basic_ostream@").and_then(|rest| rest.strip_suffix("@Z")) {
        Some(rest) if rest.ends_with("QEAAAEAV01@N") || rest.ends_with("QEAAAEAV01@O") => Kind::ObjectAndDouble,
        Some(rest) if rest.ends_with("QEAAAEAV01@M") => Kind::ObjectAndFloat,
        _ => Kind::Integers,
    }
}

const HANDLES: u64 = 0x7e56_0000_0000;
const APART: u64 = 0x1_0000;
/// `fgo_modules`. A name stays where it is once it is there.
#[derive(Default)]
pub struct Modules(Mutex<Vec<CString>>);
impl Modules {
    fn handle(&self, name: &CStr) -> u64 {
        let mut name = name.to_bytes().to_ascii_lowercase();
        if name.len() > 4 && !name.ends_with(b".dll") {
            name.extend(b".dll");
        }
        let mut known = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        let place = known.iter().position(|module| module.as_bytes() == name).unwrap_or_else(|| {
            known.push(CString::new(name).unwrap_or_default());
            known.len() - 1
        });
        HANDLES + APART * (place as u64 + 1)
    }
    fn name(&self, handle: u64) -> *const c_char {
        let place = (handle.wrapping_sub(HANDLES) / APART).wrapping_sub(1);
        let known = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        usize::try_from(place).ok().and_then(|place| known.get(place)).map_or(c"".as_ptr(), |module| module.as_ptr())
    }
}
/// The value, if this "name=value" is the variable's.
fn value_of<'a>(variable: &'a [u8], name: &[u8]) -> Option<&'a [u8]> {
    let (there, rest) = variable.split_at_checked(name.len())?;
    rest.strip_prefix(b"=").filter(|_| there.eq_ignore_ascii_case(name))
}

mod ffi {
    use super::*;
    use std::ptr::null;

    /// # Safety
    /// A text, or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_binding_kind(name: *const c_char, cpp: u32) -> Kind {
        // SAFETY: the caller's promise.
        let name = if name.is_null() { return Kind::None } else { unsafe { CStr::from_ptr(name) } };
        name.to_str().map_or(Kind::None, |name| kind(name, cpp != 0))
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_modules_create() -> *mut Modules {
        Box::into_raw(Box::default())
    }
    /// # Safety
    /// Every function here: the modules are null or from `fgo_modules_create`; not used after this one.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_modules_destroy(modules: *mut Modules) {
        if !modules.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(modules) });
        }
    }
    /// # Safety
    /// See `fgo_modules_destroy`; and a text, or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_modules_handle(modules: *mut Modules, name: *const c_char) -> u64 {
        // SAFETY: the caller's promise.
        unsafe { modules.as_ref() }.filter(|_| !name.is_null()).map_or(0, |modules| modules.handle(unsafe { CStr::from_ptr(name) }))
    }
    /// # Safety
    /// See `fgo_modules_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_modules_name(modules: *const Modules, handle: u64) -> *const c_char {
        // SAFETY: the caller's promise.
        unsafe { modules.as_ref() }.map_or(c"".as_ptr(), |modules| modules.name(handle))
    }
    /// # Safety
    /// A list of texts that ends with a null, and a text; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_binding_variable(block: *const *const c_char, name: *const c_char) -> *const c_char {
        if block.is_null() || name.is_null() {
            return null();
        }
        // SAFETY: the caller's promise; the list is read up to its null.
        let (name, variables) = unsafe { (CStr::from_ptr(name).to_bytes(), (0..).map(|i| *block.add(i)).take_while(|text| !text.is_null())) };
        if name.is_empty() || name.contains(&b'=') {
            return null();
        }
        // SAFETY: each is a text, and a value ends where its variable does.
        let mut values = variables.filter_map(|text| value_of(unsafe { CStr::from_ptr(text) }.to_bytes(), name));
        values.next().map_or(null(), |value| value.as_ptr().cast())
    }
}
