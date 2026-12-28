//! What the game's start finds of its process (contract: `src/guest/boot/startup_contract.h`): its arguments and environment,
//! the handlers it registers (kept, never called here), and Windows' sockets, COM and timers, each given back at the end.
use crate::{Status, blob::Result};
use std::{
    cell::{Cell, UnsafeCell},
    ffi::{CStr, c_char, c_void},
    ptr::{self, null_mut},
    thread::{self, ThreadId},
};

const MOST: usize = 32;
const TEXT_BYTES: usize = 1024;
/// Windows' own services, or none.
const NATIVE_LOCAL: u32 = 1;
const ARGV_NONE: u32 = 0;
const ARGV_EXPANDED: u32 = 2;
const ARGV_NOT_CONFIGURED: u32 = 3;
const APP_GUI: u32 = 2;
/// The C library's `EINVAL`.
const NOT_EXPANDED: i32 = 22;
/* what the game is told when there is no such service: WSASYSNOTREADY, E_NOTIMPL and TIMERR_NOCANDO */
const NO_SOCKETS: i32 = 10091;
const NO_COM: i32 = 0x8000_4001_u32 as i32;
const NO_TIMER: u32 = 97;

/// `fgo_boot_wsa_result`
#[repr(C)]
pub struct Sockets {
    pub native_result: i32,
    pub version: u16,
    pub highest_version: u16,
    pub max_sockets: u16,
    pub max_udp_datagram: u16,
    /// Windows' own: never looked at.
    pub vendor_information: *const c_void,
    pub description: [u8; 257],
    pub system_status: [u8; 129],
}
impl Sockets {
    fn none() -> Self {
        Self {
            native_result: NO_SOCKETS,
            version: 0,
            highest_version: 0,
            max_sockets: 0,
            max_udp_datagram: 0,
            vendor_information: ptr::null(),
            description: [0; 257],
            system_status: [0; 129],
        }
    }
}
/// Windows' services. Each is taken as often as it is given back.
#[cfg(windows)]
mod system {
    use super::*;

    /// `WSADATA`
    #[repr(C)]
    struct Data {
        version: u16,
        highest_version: u16,
        max_sockets: u16,
        max_udp_datagram: u16,
        vendor_information: *const c_void,
        description: [u8; 257],
        system_status: [u8; 129],
    }
    #[link(name = "ws2_32")]
    unsafe extern "system" {
        fn WSAStartup(version: u16, data: *mut Data) -> i32;
        fn WSACleanup() -> i32;
        fn WSAGetLastError() -> i32;
    }
    #[link(name = "ole32")]
    unsafe extern "system" {
        fn CoInitializeEx(reserved: *mut c_void, flags: u32) -> i32;
        fn CoUninitialize();
    }
    #[link(name = "winmm")]
    unsafe extern "system" {
        fn timeBeginPeriod(period: u32) -> u32;
        fn timeEndPeriod(period: u32) -> u32;
    }
    pub fn sockets(version: u16) -> Sockets {
        let mut d = Data {
            version: 0,
            highest_version: 0,
            max_sockets: 0,
            max_udp_datagram: 0,
            vendor_information: ptr::null(),
            description: [0; 257],
            system_status: [0; 129],
        };
        // SAFETY: room for the answer.
        let native_result = unsafe { WSAStartup(version, &mut d) };
        if native_result != 0 {
            return Sockets { native_result, ..Sockets::none() };
        }
        Sockets {
            native_result,
            version: d.version,
            highest_version: d.highest_version,
            max_sockets: d.max_sockets,
            max_udp_datagram: d.max_udp_datagram,
            vendor_information: d.vendor_information,
            description: d.description,
            system_status: d.system_status,
        }
    }
    /// 0: done.
    pub fn end_sockets() -> i32 {
        // SAFETY: after one `sockets` that went well, as for the functions below.
        unsafe { WSACleanup() }
    }
    pub fn socket_error() -> Option<i32> {
        // SAFETY: a number of this thread.
        Some(unsafe { WSAGetLastError() })
    }
    /// Negative: refused.
    pub fn com(flags: u32) -> i32 {
        // SAFETY: nothing is given to it.
        unsafe { CoInitializeEx(null_mut(), flags) }
    }
    pub fn end_com() {
        // SAFETY: as `end_sockets`, on the same thread.
        unsafe { CoUninitialize() }
    }
    /// 0: done.
    pub fn timer(period: u32) -> u32 {
        // SAFETY: a number.
        unsafe { timeBeginPeriod(period) }
    }
    /// 0: done.
    pub fn end_timer(period: u32) -> u32 {
        // SAFETY: as `end_sockets`.
        unsafe { timeEndPeriod(period) }
    }
}
/// There are none of them elsewhere: `Startup::native` never lets it come to this.
#[cfg(not(windows))]
mod system {
    use super::*;
    pub fn sockets(_: u16) -> Sockets {
        Sockets::none()
    }
    pub fn end_sockets() -> i32 {
        -1
    }
    pub fn socket_error() -> Option<i32> {
        None
    }
    pub fn com(_: u32) -> i32 {
        NO_COM
    }
    pub fn end_com() {}
    pub fn timer(_: u32) -> u32 {
        NO_TIMER
    }
    pub fn end_timer(_: u32) -> u32 {
        NO_TIMER
    }
}

type Text = UnsafeCell<[u8; TEXT_BYTES]>;
/// Texts that the game may change, and the table of them with a null at its end.
struct Table {
    texts: Box<[Text]>,
    list: Box<[UnsafeCell<*mut c_char>]>,
}
impl Table {
    /// None: one is too long.
    fn new(texts: &[&CStr]) -> Option<Self> {
        let copied = |t: &&CStr| {
            let (t, mut own) = (t.to_bytes_with_nul(), [0; TEXT_BYTES]);
            own.get_mut(..t.len())?.copy_from_slice(t);
            Some(UnsafeCell::new(own))
        };
        let texts = texts.iter().map(copied).collect::<Option<Box<[Text]>>>()?;
        let list = (0..=MOST).map(|i| UnsafeCell::new(texts.get(i).map_or(null_mut(), |t| t.get().cast()))).collect();
        Some(Self { texts, list })
    }
    fn first(&self) -> *mut *mut c_char {
        UnsafeCell::raw_get(self.list.as_ptr())
    }
}
/// `fgo_boot_startup`: for the thread that made it. The game writes to the cells that it is given (`Cells`).
pub struct Startup {
    owner: ThreadId,
    backend: u32,
    arguments: Table,
    environment: Table,
    argc: Cell<i32>,
    argv: Cell<*mut *mut c_char>,
    argv_mode: Cell<u32>,
    environment_initialized: Cell<u32>,
    app_type: Cell<u32>,
    sockets: Cell<u32>,
    com: Cell<u32>,
    /// A period, and how often it was asked for.
    timers: [Cell<(u32, u32)>; 16],
    math_handler: Cell<u64>,
    invalid_handler: Cell<u64>,
    unhandled_filter: Cell<u64>,
}
/// `fgo_boot_startup_cells`: good for as long as the `Startup`.
#[repr(C)]
pub struct Cells {
    argc: *mut i32,
    argv: *mut *mut *mut c_char,
    environment: *mut *mut c_char,
}
/// `fgo_boot_startup_snapshot`
#[repr(C)]
pub struct Snapshot {
    interface_version: u32,
    backend: u32,
    argv_mode: u32,
    environment_initialized: u32,
    app_type: u32,
    winsock_references: u32,
    com_references: u32,
    timer_requests: u32,
    guest_math_handler: u64,
    guest_invalid_parameter_handler: u64,
    guest_unhandled_filter: u64,
}
/// What Windows answered, for the game, with whether that was a success.
type Answer<T> = (T, Status);

impl Startup {
    fn new(backend: u32, arguments: &[&CStr], environment: &[&CStr]) -> Result<Self> {
        let named = |e: &&CStr| e.to_bytes().iter().position(|c| *c == b'=').is_some_and(|at| at > 0);
        let good = backend <= NATIVE_LOCAL && arguments.len() <= MOST && environment.len() <= MOST && environment.iter().all(named);
        let (Some(arguments), Some(environment), true) = (Table::new(arguments), Table::new(environment), good) else { return Err(Status::Invalid) };
        Ok(Self {
            owner: thread::current().id(),
            backend,
            argc: Cell::new(arguments.texts.len() as i32),
            argv: Cell::new(arguments.first()),
            arguments,
            environment,
            argv_mode: Cell::new(ARGV_NOT_CONFIGURED),
            environment_initialized: Cell::new(0),
            app_type: Cell::new(0),
            sockets: Cell::new(0),
            com: Cell::new(0),
            timers: Default::default(),
            math_handler: Cell::new(0),
            invalid_handler: Cell::new(0),
            unhandled_filter: Cell::new(0),
        })
    }
    fn native(&self) -> bool {
        cfg!(windows) && self.backend == NATIVE_LOCAL
    }
    /// The game's argument table: none, or as it was given. It does not get one with the wildcards filled in.
    fn configure_argv(&self, mode: u32) -> Answer<i32> {
        if mode == ARGV_EXPANDED {
            return (NOT_EXPANDED, Status::Unavailable);
        }
        let none = mode == ARGV_NONE;
        self.argv_mode.set(mode);
        self.argc.set(if none { 0 } else { self.arguments.texts.len() as i32 });
        self.argv.set(if none { null_mut() } else { self.arguments.first() });
        (0, Status::Ok)
    }
    fn sockets(&self, version: u16) -> Answer<Sockets> {
        let Some(count) = self.sockets.get().checked_add(1).filter(|_| self.native()) else { return (Sockets::none(), Status::Unavailable) };
        let answer = system::sockets(version);
        if answer.native_result != 0 {
            return (answer, Status::DriverError);
        }
        self.sockets.set(count);
        (answer, Status::Ok)
    }
    fn socket_error(&self) -> Answer<i32> {
        match system::socket_error().filter(|_| self.native()) {
            Some(e) => (e, Status::Ok),
            None => (NO_SOCKETS, Status::Unavailable),
        }
    }
    fn end_sockets(&self) -> Answer<i32> {
        let Some(left) = self.sockets.get().checked_sub(1).filter(|_| self.native()) else { return (-1, Status::Unavailable) };
        let answer = system::end_sockets();
        if answer != 0 {
            return (answer, Status::DriverError);
        }
        self.sockets.set(left);
        (answer, Status::Ok)
    }
    fn com(&self, flags: u32) -> Answer<i32> {
        let Some(count) = self.com.get().checked_add(1).filter(|_| self.native()) else { return (NO_COM, Status::Unavailable) };
        let answer = system::com(flags);
        if answer < 0 {
            return (answer, Status::DriverError);
        }
        self.com.set(count);
        (answer, Status::Ok)
    }
    fn end_com(&self) -> Status {
        let Some(left) = self.com.get().checked_sub(1) else { return Status::Unavailable };
        system::end_com();
        self.com.set(left);
        Status::Ok
    }
    fn timer(&self, period: u32) -> Answer<u32> {
        if !self.native() {
            return (NO_TIMER, Status::Unavailable);
        }
        let same = self.timers.iter().find(|t| t.get().1 != 0 && t.get().0 == period);
        let Some(slot) = same.or_else(|| self.timers.iter().find(|t| t.get().1 == 0)) else { return (NO_TIMER, Status::Unavailable) };
        let Some(count) = slot.get().1.checked_add(1) else { return (NO_TIMER, Status::Unavailable) };
        let answer = system::timer(period);
        if answer != 0 {
            return (answer, Status::DriverError);
        }
        slot.set((period, count));
        (answer, Status::Ok)
    }
    fn end_timer(&self, period: u32) -> Answer<u32> {
        let slot = self.timers.iter().find(|t| t.get().1 != 0 && t.get().0 == period);
        let Some(slot) = slot.filter(|_| self.native()) else { return (NO_TIMER, Status::Unavailable) };
        let answer = system::end_timer(period);
        if answer != 0 {
            return (answer, Status::DriverError);
        }
        slot.set((period, slot.get().1 - 1));
        (answer, Status::Ok)
    }
    /// Gives back all that is still taken.
    fn end(&self) -> Status {
        let mut result = Status::Ok;
        for _ in 0..self.sockets.take() {
            if system::end_sockets() != 0 {
                result = Status::DriverError;
            }
        }
        for _ in 0..self.com.take() {
            system::end_com();
        }
        for (period, count) in self.timers.iter().map(Cell::take) {
            for _ in 0..count {
                if system::end_timer(period) != 0 {
                    result = Status::DriverError;
                }
            }
        }
        result
    }
    fn snapshot(&self) -> Snapshot {
        Snapshot {
            interface_version: 1,
            backend: self.backend,
            argv_mode: self.argv_mode.get(),
            environment_initialized: self.environment_initialized.get(),
            app_type: self.app_type.get(),
            winsock_references: self.sockets.get(),
            com_references: self.com.get(),
            timer_requests: self.timers.iter().fold(0, |sum, t| t.get().1.wrapping_add(sum)),
            guest_math_handler: self.math_handler.get(),
            guest_invalid_parameter_handler: self.invalid_handler.get(),
            guest_unhandled_filter: self.unhandled_filter.get(),
        }
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::slice;

    /// `fgo_boot_startup_desc`
    #[repr(C)]
    pub struct Description {
        interface_version: u32,
        backend: u32,
        argc: i32,
        argv: *const *const c_char,
        environment_count: u32,
        environment: *const *const c_char,
    }
    /// # Safety
    /// Null, or `count` texts or nulls, when there are not too many of them.
    unsafe fn texts<'a>(list: *const *const c_char, count: usize) -> Option<Vec<&'a CStr>> {
        if count == 0 {
            return Some(Vec::new());
        }
        if count > MOST || list.is_null() {
            return None;
        }
        // SAFETY: the caller's.
        unsafe { slice::from_raw_parts(list, count).iter().map(|t| (!t.is_null()).then(|| CStr::from_ptr(*t))).collect() }
    }
    /// The state, on its own thread.
    ///
    /// # Safety
    /// Null or a live one.
    unsafe fn own<'a>(s: *const Startup) -> Option<&'a Startup> {
        // SAFETY: the caller's; other threads see only `owner`, which never changes.
        unsafe { (!s.is_null() && (&raw const (*s).owner).read() == thread::current().id()).then(|| &*s) }
    }
    /// # Safety
    /// Every function here: pointers are null or valid for what they are, texts end with a NUL, and a state is null or from
    /// here and not yet destroyed.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_startup_create(d: *const Description, out: *mut *mut Startup) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), false) = (d.as_ref().filter(|d| d.interface_version == 1), out.is_null()) else { return Status::Invalid };
            let argc = usize::try_from(d.argc).unwrap_or(usize::MAX);
            let (Some(arguments), Some(environment)) = (texts(d.argv, argc), texts(d.environment, d.environment_count as usize)) else {
                return Status::Invalid;
            };
            Startup::new(d.backend, &arguments, &environment).map(|s| out.write(Box::into_raw(Box::new(s)))).into()
        }
    }
    /// # Safety
    /// See `fgo_boot_startup_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_startup_destroy(s: *mut Startup) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(state) = own(s) else { return Status::Invalid };
            let result = state.end();
            drop(Box::from_raw(s));
            result
        }
    }
    /// One function each: what it gives is written to `out`, which is there.
    macro_rules! gives {
        ($($name:ident($($arg:ident: $kind:ty),*) -> $out:ty $(, if $good:expr)? => |$s:ident| $do:expr;)*) => {$(
            /// # Safety
            /// See `fgo_boot_startup_create`.
            #[unsafe(no_mangle)]
            pub unsafe extern "C" fn $name(s: *const Startup, $($arg: $kind,)* out: *mut $out) -> Status {
                // SAFETY: the caller's promise.
                let (Some($s), false) = (unsafe { own(s) }, out.is_null() $(|| !$good)?) else { return Status::Invalid };
                let (value, status): Answer<$out> = $do;
                // SAFETY: the caller's promise.
                unsafe { out.write(value) }
                status
            }
        )*};
    }
    gives! {
        fgo_boot_startup_get_cells() -> Cells => |s| (Cells { argc: s.argc.as_ptr(), argv: s.argv.as_ptr(), environment: s.environment.first() }, Status::Ok);
        fgo_boot_startup_get_snapshot() -> Snapshot => |s| (s.snapshot(), Status::Ok);
        fgo_boot_startup_configure_argv(mode: u32) -> i32, if mode <= ARGV_EXPANDED => |s| s.configure_argv(mode);
        fgo_boot_startup_initialize_environment() -> i32 => |s| { s.environment_initialized.set(1); (0, Status::Ok) };
        fgo_boot_startup_set_guest_invalid_handler(callback: u64) -> u64 => |s| (s.invalid_handler.replace(callback), Status::Ok);
        fgo_boot_startup_set_guest_unhandled_filter(callback: u64) -> u64 => |s| (s.unhandled_filter.replace(callback), Status::Ok);
        fgo_boot_startup_wsa_startup(version: u16) -> Sockets => |s| s.sockets(version);
        fgo_boot_startup_wsa_last_error() -> i32 => |s| s.socket_error();
        fgo_boot_startup_wsa_cleanup() -> i32 => |s| s.end_sockets();
        fgo_boot_startup_co_initialize(flags: u32) -> i32 => |s| s.com(flags);
        fgo_boot_startup_time_begin(period: u32) -> u32 => |s| s.timer(period);
        fgo_boot_startup_time_end(period: u32) -> u32 => |s| s.end_timer(period);
    }
    /// # Safety
    /// See `fgo_boot_startup_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_startup_set_app_type(s: *const Startup, kind: u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { own(s) }.filter(|_| kind <= APP_GUI).map(|s| s.app_type.set(kind)).ok_or(Status::Invalid).into()
    }
    /// # Safety
    /// See `fgo_boot_startup_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_startup_set_guest_math_handler(s: *const Startup, callback: u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe { own(s) }.map(|s| s.math_handler.set(callback)).ok_or(Status::Invalid).into()
    }
    /// # Safety
    /// See `fgo_boot_startup_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_startup_co_uninitialize(s: *const Startup) -> Status {
        // SAFETY: the caller's promise.
        unsafe { own(s) }.map_or(Status::Invalid, Startup::end_com)
    }
}
