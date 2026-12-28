//! The small answers of the system to the game (contract: `src/guest/boot/executor/guest_answers.h`): arithmetic of the C
//! runtime, bytes, the start of the program, services that this program does not have, and the message loop.
use super::eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX, RSP};
use crate::{
    Status,
    boot_files::{Files, ffi::fgo_boot_files_app_directory},
    engine::Surface,
    network_state::{Network, ffi::*},
    startup_contract::{Startup, ffi::*},
    virtual_lan::{Lan, ffi::fgo_vlan_socket},
};
use std::{
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
    mem::MaybeUninit,
    sync::atomic::{AtomicBool, AtomicU32, Ordering::Relaxed},
};

/* the errors of Windows */
const NOT_SUPPORTED: u32 = 50;
const INSUFFICIENT_BUFFER: u32 = 122;
const NO_INTERFACE: u64 = 0x8000_4002;
const NOT_IMPLEMENTED: u64 = 0x8000_4001;
const NOT_REGISTERED: u64 = 0x8004_0154;
/* `GetSystemMetrics` */
const WIDTH: u32 = 0;
const HEIGHT: u32 = 1;
const DIGITIZER: u32 = 94;
/// A message record: 48 bytes, with the message at 8.
const RECORD: u64 = 48;
const WM_QUIT: u32 = 0x12;
/// The game's program has no more than this in front of its name.
const PATH: usize = 16384;
/// What makes a socket in the game: UDP, a listener, a client, and the versus library's ping.
const SOCKET_MAKERS: [u32; 4] = [0x10_4a40, 0x11_9d90, 0x11_9e90, 0x10f_5d80];

/// `fgo_answers_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    function_at: unsafe extern "C" fn(u64) -> u32,
    start_passes: unsafe extern "C" fn() -> u32,
    now: unsafe extern "C" fn() -> u64,
    last_error: unsafe extern "C" fn(u32),
    socket_error: unsafe extern "C" fn() -> *mut i32,
    lock_files: unsafe extern "C" fn(u32),
    surface: unsafe extern "C" fn(u32, *mut Surface) -> u32,
    window_callbacks: unsafe extern "C" fn(*mut u32) -> u32,
    startup: *mut Startup,
    files: *mut Files,
    network: *const Network,
    lan: *mut Lan,
    lan_node: u32,
    arcade: u32,
    legacy: u32,
    peeks: *mut u64,
    armed_at: *const u32,
    start_state: *const u32,
    quit_at: *const u64,
    most_peeks: u64,
    most_start_passes: u64,
    image: u64,
    image_bytes: u64,
}
/// How often the log still tells something.
struct Told(AtomicU32);
impl Told {
    const fn at_most(n: u32) -> Self {
        Self(AtomicU32::new(n))
    }
    fn again(&self) -> bool {
        self.0.try_update(Relaxed, Relaxed, |n| n.checked_sub(1)).is_ok()
    }
}
/// The services that a system may not have: how often each was told.
#[cfg_attr(windows, allow(dead_code))]
struct Missing {
    sockets: Told,
    sockets_end: Told,
    socket_error: Told,
    com: Told,
    timer: Told,
    timer_end: Told,
}
/// `fgo_answers`
pub struct Answers {
    host: Host,
    quit: AtomicBool,
    /// The game was told to end.
    ended: AtomicBool,
    missing: Missing,
    offline: Told,
    com_end: Told,
    module_name: Told,
}
/// Why the run stops, by the number of the header.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Trouble {
    Unavailable = 1,
    Division = 2,
    OtherModule = 3,
    OtherMessage = 4,
}
use Trouble::Unavailable;
/// None: the game's result register stays as it is.
type Answer = Result<Option<u64>, Trouble>;
fn give(value: impl Into<u64>) -> Answer {
    Ok(Some(value.into()))
}
fn number(value: i32) -> Answer {
    give(value.cast_unsigned())
}
/// A service's answer. A failure of the system is the game's to know, when the system did tell one.
fn served(status: Status, failed: bool) -> Result<(), Trouble> {
    match status {
        Status::Ok => Ok(()),
        Status::DriverError if failed => Ok(()),
        // The answer of a system without that service.
        Status::Unavailable if failed && !cfg!(windows) => Ok(()),
        _ => Err(Unavailable),
    }
}
fn ok(status: Status) -> Result<(), Trouble> {
    if status == Status::Ok { Ok(()) } else { Err(Unavailable) }
}

/// `_fdtest` and `_dtest`: a short that tells what sort of number it is.
fn sort_of(top: bool, bottom: bool, rest: bool) -> u64 {
    let sort: i16 = match (top, bottom, rest) {
        (true, _, true) => 2,
        (true, _, false) => 1,
        (_, true, false) => 0,
        (_, true, true) => -2,
        _ => -1,
    };
    sort.cast_unsigned().into()
}
/// Dotted decimal to an address in the order of the network; all ones when it is none.
fn address(text: impl Iterator<Item = u8>) -> u32 {
    let mut text: Vec<u8> = text.collect();
    // One more dot after a whole address was always let through.
    if text.iter().filter(|b| **b == b'.').count() == 4 && text.last() == Some(&b'.') {
        text.pop();
    }
    let parts = text.split(|b| *b == b'.').map(|part| {
        let digits = !part.is_empty() && part.iter().all(u8::is_ascii_digit);
        digits.then(|| part.iter().fold(0u32, |v, d| v.saturating_mul(10).saturating_add(u32::from(d - b'0'))))
    });
    let bytes: Option<Vec<u8>> = parts.map(|v| v.and_then(|v| v.try_into().ok())).collect();
    bytes.and_then(|b| b.try_into().ok()).map_or(u32::MAX, u32::from_le_bytes)
}

unsafe extern "C" {
    fn frexp(value: f64, exponent: *mut i32) -> f64;
    fn modf(value: f64, whole: *mut f64) -> f64;
    fn modff(value: f32, whole: *mut f32) -> f32;
}

/// One call of the game.
struct Call<'a> {
    a: &'a Answers,
    m: Machine,
    ret: u64,
    name: &'a CStr,
}
macro_rules! say { ($call:expr, $($text:tt)*) => { $call.a.log(format_args!($($text)*)) } }
impl Answers {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        // SAFETY: the host's function, with a text that lives through the call.
        unsafe { (self.host.log)(line.as_ptr()) }
    }
}
// SAFETY (all of them): `fgo_answers_create`'s caller promises that the host's functions can be called, that its objects live as
// long as this, and that they are used here from the threads they may be used from.
impl Call<'_> {
    fn host(&self) -> &Host {
        &self.a.host
    }
    fn low(&self, register: usize) -> u32 {
        self.m.general(register) as u32
    }
    /// Where the game goes on, as the log names places.
    fn from(&self) -> u64 {
        let Host { image, image_bytes, .. } = *self.host();
        self.ret.checked_sub(image).filter(|at| *at < image_bytes).unwrap_or(self.ret)
    }
    fn error(&self, code: u32) {
        unsafe { (self.host().last_error)(code) }
    }
    /// Linux has none of these services: said a few times.
    fn missing(&self, told: &Told, status: Status, what: &str, failure: u32) {
        if cfg!(not(windows)) && status == Status::Unavailable && told.again() {
            say!(self, "SERVICE C12: {what} unavailable on Linux; native failure 0x{failure:08x} returned to original caller; no native service acquired");
        }
    }
    /// The double in a vector register; a result fills the whole register.
    fn double(&self, register: usize) -> f64 {
        f64::from_bits(self.m.vector(register) as u64)
    }
    fn set_double(&self, value: f64) {
        self.m.set_vector(0, value.to_bits().into());
    }

    fn answer(&self, call: u32) -> Answer {
        let (m, memory) = (self.m, self.m.memory);
        let (first, second) = (m.general(RCX), m.general(RDX));
        let startup = self.host().startup;
        match call {
            0 => give((m.vector(0) as u32 >> 16) & 0x8000),
            1 => give((m.vector(0) as u64 >> 48) & 0x8000),
            2 => {
                let v: u32 = memory.get(first);
                let (e, rest) = (v >> 23 & 0xff, v << 9 != 0);
                give(sort_of(e == 0xff, e == 0, rest))
            }
            3 => {
                let v: u64 = memory.get(first);
                let (e, rest) = (v >> 52 & 0x7ff, v << 12 != 0);
                give(sort_of(e == 0x7ff, e == 0, rest))
            }
            4 => give(match self.double(0).partial_cmp(&self.double(1)) {
                Some(std::cmp::Ordering::Less) => 1u32,
                Some(std::cmp::Ordering::Equal) => 2,
                Some(std::cmp::Ordering::Greater) => 4,
                None => 0,
            }),
            5 => {
                let mut exponent = 0;
                let value = unsafe { frexp(self.double(0), &mut exponent) };
                memory.set(second, exponent.cast_unsigned());
                self.set_double(value);
                Ok(None)
            }
            6 => {
                let mut whole = 0.0;
                let rest = unsafe { modf(self.double(0), &mut whole) };
                memory.set(second, whole.to_bits());
                self.set_double(rest);
                Ok(None)
            }
            7 => {
                let value = f32::from_bits(m.vector(0) as u32);
                let mut whole = 0.0;
                let rest = unsafe { modff(value, &mut whole) };
                memory.set(second, whole.to_bits());
                m.set_vector(0, rest.to_bits().into());
                Ok(None)
            }
            8 => {
                let [n, d] = [RCX, RDX].map(|r| self.low(r).cast_signed());
                let (Some(quotient), Some(rest)) = (n.checked_div(d), n.checked_rem(d)) else { return Err(Trouble::Division) };
                give(u64::from(quotient.cast_unsigned()) | u64::from(rest.cast_unsigned()) << 32)
            }
            9 => give((first as u16).swap_bytes()),
            10 => give((first as u32).swap_bytes()),
            11 => give(if first == 0 { u32::MAX } else { address(memory.text(first)) }),
            12 => ok(unsafe { fgo_boot_startup_set_app_type(startup, first as u32) }).map(|()| None),
            13 => {
                let mut result = -1;
                match unsafe { fgo_boot_startup_configure_argv(startup, first as u32, &mut result) } {
                    Status::Unavailable => Err(Unavailable),
                    _ => number(result),
                }
            }
            14 => {
                let mut result = -1;
                ok(unsafe { fgo_boot_startup_initialize_environment(startup, &mut result) })?;
                number(result)
            }
            15 => ok(unsafe { fgo_boot_startup_set_guest_math_handler(startup, first) }).map(|()| None),
            16 | 17 => {
                let mut old = 0;
                ok(unsafe {
                    match call {
                        16 => fgo_boot_startup_set_guest_invalid_handler(startup, first, &mut old),
                        _ => fgo_boot_startup_set_guest_unhandled_filter(startup, first, &mut old),
                    }
                })?;
                give(old)
            }
            18 => self.sockets(),
            19 => {
                let mut result = 0;
                let status = unsafe { fgo_boot_startup_wsa_cleanup(startup, &mut result) };
                served(status, result != 0)?;
                self.missing(&self.a.missing.sockets_end, status, "WSACleanup", result.cast_unsigned());
                number(result)
            }
            20 => {
                let mut result = unsafe { *(self.host().socket_error)() };
                if result == 0 {
                    let status = unsafe { fgo_boot_startup_wsa_last_error(startup, &mut result) };
                    // The question itself does not fail on Windows.
                    if status == Status::DriverError {
                        return Err(Unavailable);
                    }
                    served(status, result != 0)?;
                    self.missing(&self.a.missing.socket_error, status, "WSAGetLastError", result.cast_unsigned());
                }
                number(result)
            }
            21 => self.socket(),
            22 => {
                let mut result = 0;
                if first != 0 {
                    return Err(Unavailable);
                }
                let status = unsafe { fgo_boot_startup_co_initialize(startup, second as u32, &mut result) };
                served(status, result < 0)?;
                self.missing(&self.a.missing.com, status, "CoInitializeEx", result.cast_unsigned());
                number(result)
            }
            // The game's way out calls it once more than it had begun: nothing of the game's is left to give back then, and what is
            // the program's own is not given back for it.
            23 => match unsafe { fgo_boot_startup_co_uninitialize(startup) } {
                Status::Ok => Ok(None),
                Status::Unavailable => {
                    if self.a.com_end.again() {
                        say!(self, "SERVICE COM: CoUninitialize with no outstanding guest initialisation: nothing released (from {:x})", self.from());
                    }
                    Ok(None)
                }
                _ => Err(Unavailable),
            },
            24 | 25 => {
                let mut result = 0;
                let a = &self.a.missing;
                let (status, told, what) = unsafe {
                    match call {
                        24 => (fgo_boot_startup_time_begin(startup, first as u32, &mut result), &a.timer, "timeBeginPeriod"),
                        _ => (fgo_boot_startup_time_end(startup, first as u32, &mut result), &a.timer_end, "timeEndPeriod"),
                    }
                };
                served(status, result != 0)?;
                self.missing(told, status, what, result);
                give(result)
            }
            26 => self.module_name(),
            27 => {
                let out = m.general(R9);
                if out != 0 {
                    memory.set(out, 0u64);
                }
                say!(self, "C20 DirectInput interface unavailable; output null, HRESULT E_NOINTERFACE");
                give(NO_INTERFACE)
            }
            28 => {
                say!(self, "C20 movie-decoder provider unavailable; MFStartup E_NOTIMPL");
                give(NOT_IMPLEMENTED)
            }
            29 => {
                let out: u64 = memory.get(m.general(RSP) + 0x20);
                if out != 0 {
                    memory.set(out, 0u64);
                }
                let (a, b): (u32, u16) = if first != 0 { (memory.get(first), memory.get(first + 4)) } else { (0, 0) };
                say!(
                    self,
                    "C19 COM class provider unavailable: CoCreateInstance({{{a:08x}-{b:04x}-...}}) answered REGDB_E_CLASSNOTREG (from {:x})",
                    self.from()
                );
                give(NOT_REGISTERED)
            }
            30 => self.metric(first as u32),
            31 => give(first as u32),
            32 => {
                let name = self.name.to_string_lossy();
                say!(self, "SERVICE symbols: {name} answered FALSE from {:x}: no symbol handler in this runtime", self.from());
                self.error(NOT_SUPPORTED);
                give(0u32)
            }
            33 => self.peek(first),
            34 => self.show(second as u32),
            // Only the record of the end comes here: it is no character, and there is no window procedure for it.
            35 if self.a.ended.load(Relaxed) && first != 0 && memory.get::<u32>(first + 8) == WM_QUIT => give(0u32),
            35 => Err(Trouble::OtherMessage),
            _ => Err(Unavailable),
        }
    }
    fn sockets(&self) -> Answer {
        /// `WSADATA`
        #[repr(C)]
        struct Data {
            versions: [u16; 2],
            most: [u16; 2],
            vendor: u64,
            description: [u8; 257],
            status: [u8; 129],
            zero: [u8; 6],
        }
        let mut found = MaybeUninit::zeroed();
        // SAFETY: numbers, bytes and a pointer: all zero is one.
        let (status, found) = unsafe {
            let status = fgo_boot_startup_wsa_startup(self.host().startup, self.low(RCX) as u16, found.as_mut_ptr());
            (status, found.assume_init())
        };
        served(status, found.native_result != 0)?;
        self.missing(&self.a.missing.sockets, status, "WSAStartup", found.native_result.cast_unsigned());
        let out = self.m.general(RDX);
        if out != 0 {
            let data = Data {
                versions: [found.version, found.highest_version],
                most: [found.max_sockets, found.max_udp_datagram],
                vendor: found.vendor_information.expose_provenance() as u64,
                description: found.description,
                status: found.system_status,
                zero: [0; 6],
            };
            self.m.memory.copy(out, (&raw const data).expose_provenance() as u64, size_of::<Data>());
        }
        number(found.native_result)
    }
    /// A socket of the virtual LAN, or the error of a computer without a network: nothing of the system is asked.
    fn socket(&self) -> Answer {
        let host = self.host();
        let owner = unsafe { (host.function_at)(self.ret) };
        let [family, kind, protocol] = [RCX, RDX, R8].map(|r| self.low(r).cast_signed());
        let makers = if host.lan.is_null() { &SOCKET_MAKERS[..] } else { &SOCKET_MAKERS[..3] };
        if host.arcade == 0 || !makers.contains(&owner) {
            return Err(Unavailable);
        }
        let (mut value, mut error) = (0, 0);
        if !host.lan.is_null() {
            value = unsafe { fgo_vlan_socket(host.lan, host.lan_node, family, kind, protocol, &mut error) };
            if value == u64::MAX {
                unsafe { *(host.socket_error)() = error };
            }
            return give(value);
        }
        let stream = kind == 1;
        ok(unsafe {
            if stream {
                fgo_network_state_offline_stream(host.network, family, kind, protocol, &mut value, &mut error)
            } else {
                fgo_network_state_offline_datagram(host.network, family, kind, protocol, &mut value, &mut error)
            }
        })?;
        unsafe { *(host.socket_error)() = error };
        if self.a.offline.again() {
            let kind = if stream { "TCP" } else { "UDP" };
            say!(self, "NETWORK socket IPv4 {kind} unavailable in OFFLINE provider, error={error} ret={:x}; no endpoint created", self.from());
        }
        give(value)
    }
    /// The game's program is `ago.exe` in the directory that the files' backend calls the current one.
    fn module_name(&self) -> Answer {
        let (m, host) = (self.m, self.host());
        let (out, size) = (m.general(RDX), self.low(R8) as usize);
        if m.general(RCX) != 0 {
            return Err(Trouble::OtherModule);
        }
        let mut path = Vec::new();
        if host.legacy == 0 {
            let (mut text, mut bytes) = (vec![0u8; PATH], 0);
            let result = unsafe {
                (host.lock_files)(1);
                let result = fgo_boot_files_app_directory(host.files, text.as_mut_ptr().cast(), PATH as u64, &mut bytes);
                (host.lock_files)(0);
                result
            };
            if result != 0 || bytes == 0 {
                return Err(Unavailable);
            }
            text.truncate(bytes as usize - 1);
            path = text;
        }
        if path.last().is_some_and(|b| !matches!(b, b'\\' | b'/')) {
            path.push(b'\\');
        }
        path.extend(b"ago.exe");
        if self.a.module_name.again() {
            say!(
                self,
                "STARTUP program module path requested (from {:x}): application directory + argv[0], {} characters",
                self.ret.wrapping_sub(host.image),
                path.len()
            );
        }
        if out == 0 || size == 0 {
            self.error(INSUFFICIENT_BUFFER);
            return give(0u32);
        }
        let short = path.len() >= size;
        path.truncate(size - 1);
        let length = path.len();
        path.push(0);
        m.memory.copy(out, path.as_ptr().expose_provenance() as u64, path.len());
        if short {
            self.error(INSUFFICIENT_BUFFER);
        }
        give(if short { size } else { length } as u64)
    }
    /// The window as it is, or after a look at its messages.
    fn surface(&self, pump: bool) -> Option<Surface> {
        let mut info = MaybeUninit::zeroed();
        // SAFETY: as above; the info is numbers. The window's own callbacks do not come back here.
        unsafe { ((self.host().surface)(pump.into(), info.as_mut_ptr()) == 0).then(|| info.assume_init()) }
    }
    /// The size of the game's picture; the window may be another.
    fn metric(&self, which: u32) -> Answer {
        let info = self.surface(false).ok_or(Unavailable)?;
        match which {
            WIDTH => give(info.render_width),
            HEIGHT => give(info.render_height),
            DIGITIZER => {
                let mut there = 0;
                if unsafe { (self.host().window_callbacks)(&mut there) } != 0 || there != 0 {
                    return Err(Unavailable);
                }
                say!(self, "C20 no legacy digitizer/callback provider; SM_DIGITIZER capabilities0");
                give(0u32)
            }
            _ => Err(Unavailable),
        }
    }
    /// Once per turn of the game's main loop. The window is looked after here; of its messages the game gets only the one that
    /// ends its loop.
    fn peek(&self, message: u64) -> Answer {
        let host = self.host();
        let closed = self.surface(true).is_some_and(|w| w.close_requested != 0);
        let (time, start, peeks) = unsafe {
            let time = *host.quit_at != 0 && (host.now)() > *host.quit_at;
            let armed = *host.armed_at;
            let start = host.most_start_passes != 0
                && armed != 0
                && *host.start_state == 3
                && u64::from((host.start_passes)()) >= u64::from(armed) + host.most_start_passes;
            (time, start, *host.peeks)
        };
        let (menu, enough) = (self.a.quit.load(Relaxed), host.most_peeks != 0 && peeks >= host.most_peeks);
        if peeks == 0 {
            say!(self, "MAIN LOOP entered: first PeekMessageA from {:x}", self.from());
        }
        // SAFETY: as above.
        unsafe { *host.peeks = peeks + 1 };
        if !(closed || time || start || menu || enough) || message == 0 || self.a.ended.swap(true, Relaxed) {
            return give(0u32);
        }
        (0..RECORD).step_by(8).for_each(|at| self.m.memory.set(message + at, 0u64));
        self.m.memory.set(message + 8, WM_QUIT);
        let why = match () {
            () if start => "startup observation budget",
            () if enough => "session pass budget",
            () if time => "session time limit",
            () if menu => "Exit / Quit chosen in the game's menu",
            () => "surface closed",
        };
        say!(self, "MAIN LOOP: WM_QUIT handed to the image after {} passes ({why})", peeks + 1);
        give(1u32)
    }
    /// The window is there from the start and stays: the answer is that it was visible. The renderer has just been set up: its
    /// sizes are told, and a test may turn its own antialiasing on.
    fn show(&self, command: u32) -> Answer {
        let (memory, image) = (self.m.memory, self.host().image);
        let whole = |at: u64| memory.get::<u32>(image + at);
        let byte = |at: u64| memory.get::<u8>(image + at);
        const ANTIALIASING: u64 = 0x1c1_52cc;
        let antialiasing = whole(ANTIALIASING);
        say!(self, "C11 ShowWindow(command {command}) from {:x}: owned surface already visible", self.from());
        say!(
            self,
            "portable.render_size mode_index={} mode={}x{} preset={} quality_flags={}/{} multiplier={} flags234={}/{} internal={}x{} taa_flag_1c152cc={antialiasing}",
            whole(0x1c1_52c4),
            whole(0x1c1_5a98),
            whole(0x1c1_5a9c),
            whole(0x1c1_5368),
            byte(0x1c1_5364),
            byte(0x1c1_5365),
            whole(0x1c1_52d8),
            byte(0x1c1_52d4),
            byte(0x1c1_52d5),
            whole(0x1cb_0a48),
            whole(0x1cb_0a4c),
        );
        let wanted = std::env::var_os("FGO_TAA").or_else(|| std::env::var_os("FGO_AA"));
        if wanted.is_some_and(|w| ["1", "native", "on", "true"].iter().any(|on| w == *on)) {
            if antialiasing == 0 {
                memory.set(image + ANTIALIASING, 1u32);
                say!(self, "portable.taa: confirmed override 0x1c152cc = 1");
            } else {
                say!(self, "portable.taa: verified engine flag 0x1c152cc = 1 from -aa argument");
            }
        }
        give(1u32)
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// Every function here: the answers are null or from here, and their host is null or keeps the header's promises as long as
    /// they are in use; `cpu` holds the registers of the thread that calls, whose arguments are those of the function it called.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_create(host: *const Host) -> *mut Answers {
        // SAFETY: the caller's promise.
        unsafe { host.as_ref() }.map_or(std::ptr::null_mut(), |host| {
            let four = || Told::at_most(4);
            let missing = Missing { sockets: four(), sockets_end: four(), socket_error: four(), com: four(), timer: four(), timer_end: four() };
            Box::into_raw(Box::new(Answers {
                host: *host,
                quit: AtomicBool::new(false),
                ended: AtomicBool::new(false),
                missing,
                offline: Told::at_most(24),
                com_end: four(),
                module_name: four(),
            }))
        })
    }
    /// # Safety
    /// See `fgo_answers_create`; not used afterwards.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_destroy(a: *mut Answers) {
        if !a.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(a) });
        }
    }
    /// # Safety
    /// See `fgo_answers_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_quit(a: *const Answers) {
        // SAFETY: the caller's promise.
        if let Some(a) = unsafe { a.as_ref() } {
            a.quit.store(true, Relaxed);
        }
    }
    /// # Safety
    /// See `fgo_answers_create`; the name is null or a text.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_call(a: *const Answers, call: u32, cpu: *mut Cpu, ret: u64, name: *const c_char) -> u32 {
        // SAFETY: the caller's promise.
        let (a, m, name) = unsafe {
            let Some(a) = a.as_ref() else { return Unavailable as u32 };
            (a, Machine::new(cpu), if name.is_null() { c"" } else { CStr::from_ptr(name) })
        };
        match (Call { a, m, ret, name }).answer(call) {
            Ok(answer) => {
                if let Some(value) = answer {
                    m.set_general(RAX, value);
                }
                0
            }
            Err(trouble) => trouble as u32,
        }
    }
    /// Whether these bytes can be at that place.
    fn there(at: u64, bytes: u64) -> bool {
        at != 0 && at.checked_add(bytes).is_some()
    }
    /// # Safety
    /// See `fgo_answers_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_copy(cpu: *mut Cpu) -> u32 {
        // SAFETY: the caller's promise; the bytes are the game's to copy.
        let m = unsafe { Machine::new(cpu) };
        let [to, from, bytes] = [RCX, RDX, R8].map(|r| m.general(r));
        let good = bytes == 0 || there(to, bytes) && there(from, bytes);
        if good {
            m.memory.copy(to, from, bytes as usize);
            m.set_general(RAX, to);
        }
        good.into()
    }
    /// # Safety
    /// See `fgo_answers_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_answers_fill(cpu: *mut Cpu) -> u32 {
        // SAFETY: the caller's promise; the bytes are the game's to fill.
        unsafe {
            let m = Machine::new(cpu);
            let [to, value, bytes] = [RCX, RDX, R8].map(|r| m.general(r));
            let good = bytes == 0 || there(to, bytes);
            if good {
                if bytes != 0 {
                    std::ptr::with_exposed_provenance_mut::<u8>(to as usize).write_bytes(value as u8, bytes as usize);
                }
                m.set_general(RAX, to);
            }
            good.into()
        }
    }
}
