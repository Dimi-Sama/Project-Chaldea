//! The owned runtime's life: its folders, configuration, services, log and graphics device (contract: `src/runtime/runtime.h`).
//!
//! Callbacks of the owner receive the runtime and may call back in, so everything that changes is a `Cell` and no reference
//! that forbids it is ever held.
use crate::{
    Status,
    blob::Result,
    devices::{Channel, Deck, Input},
    engine::{self, Capture, Device, DeviceDesc, Diagnostics},
    host,
};
use std::{
    cell::{Cell, RefCell},
    ffi::{CStr, CString, c_char, c_void},
    ptr::null_mut,
};

const DATA: usize = 0;
const STATE: usize = 1;
const LOG: usize = 3;
const SERVICE_LIMIT: usize = 8;
const NAME_LIMIT: usize = 64;
const INFO: u32 = 0;
const ERROR: u32 = 2;

#[derive(Clone, Copy, PartialEq)]
#[repr(u32)]
enum Phase {
    Created = 0,
    Starting = 1,
    Running = 2,
    Stopping = 3,
    Stopped = 4,
    Failed = 5,
}
/// `fgo_runtime_config`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Config {
    pub(crate) version: u32,
    pub(crate) width: u32,
    pub(crate) height: u32,
    pub(crate) backend: u32,
    pub(crate) target_fps: u32,
}
impl Default for Config {
    fn default() -> Self {
        Self { version: 1, width: 128, height: 128, backend: 1, target_fps: 60 }
    }
}
impl Config {
    fn valid(&self) -> bool {
        let side = 16..=4096;
        self.version == 1 && side.contains(&self.width) && side.contains(&self.height) && self.backend <= 3 && (30..=240).contains(&self.target_fps)
    }
    /// "name = value" lines, each name once, over the defaults.
    fn parse(text: &[u8]) -> Option<Self> {
        const LINE: usize = 128;
        if text.len() > 4096 || text.contains(&0) {
            return None;
        }
        let mut c = Self::default();
        let mut seen = 0u32;
        for line in text.split(|&b| b == b'\n') {
            if line.len() >= LINE {
                return None;
            }
            let line = line.strip_suffix(b"\r").unwrap_or(line);
            let blank = |b: &u8| matches!(b, b' ' | b'\t');
            let start = line.iter().position(|b| !blank(b)).unwrap_or(line.len());
            let end = line.iter().rposition(|b| !blank(b)).map_or(start, |i| i + 1);
            let line = &line[start..end];
            if line.is_empty() || line[0] == b'#' {
                continue;
            }
            let equals = line.iter().position(|&b| b == b'=')?;
            let (bit, field) = match &line[..equals] {
                b"runtime.version" => (1, &mut c.version),
                b"renderer.width" => (2, &mut c.width),
                b"renderer.height" => (4, &mut c.height),
                b"renderer.backend" => (8, &mut c.backend),
                b"timing.target_fps" => (16, &mut c.target_fps),
                _ => return None,
            };
            let value = &line[equals + 1..];
            if seen & bit != 0 || value.is_empty() || !value.iter().all(u8::is_ascii_digit) {
                return None;
            }
            seen |= bit;
            *field = str::from_utf8(value).ok()?.parse().ok()?;
        }
        c.valid().then_some(c)
    }
}

/// `relative` under `root`: names with '/' between them that mean the same file on every system.
fn join(root: &[u8], relative: &[u8]) -> Result<Vec<u8>> {
    let usable = |name: &[u8]| {
        let stem = name.split(|&b| b == b'.').next().unwrap_or_default().to_ascii_uppercase();
        let reserved = matches!(&stem[..], b"CON" | b"NUL" | b"PRN" | b"AUX") || matches!(&stem[..], [b'C', b'O', b'M', b'1'..=b'9'] | [b'L', b'P', b'T', b'1'..=b'9']);
        !matches!(name.last(), None | Some(b'.' | b' ')) && !reserved && !name.iter().any(|&b| b < 32 || b == 127 || b"\\:*?\"<>|".contains(&b))
    };
    if !relative.split(|&b| b == b'/').all(usable) {
        return Err(Status::Invalid);
    }
    let slash: &[u8] = if root.ends_with(b"/") { b"" } else { b"/" };
    Some([root, slash, relative].concat()).filter(|p| p.len() < host::PATH_BYTES).ok_or(Status::Invalid)
}
fn under(path: &[u8], root: &[u8]) -> bool {
    let same = |a: &[u8], b: &[u8]| if cfg!(windows) { a.eq_ignore_ascii_case(b) } else { a == b };
    path.split_at_checked(root.len()).is_some_and(|(start, rest)| same(start, root) && (rest.is_empty() || rest[0] == b'/' || root.ends_with(b"/")))
}

/// `fgo_service` with its own copy of the name.
#[derive(Clone)]
struct Service {
    name: Vec<u8>,
    user: *mut c_void,
    start: unsafe extern "C" fn(*mut c_void) -> u32,
    ready: unsafe extern "C" fn(*mut c_void) -> u32,
    stop: unsafe extern "C" fn(*mut c_void),
}
/// `fgo_runtime`.
pub struct Runtime {
    roots: [Vec<u8>; 4],
    config: Cell<Config>,
    diagnostics: Diagnostics,
    capture: Capture,
    capture_user: *mut c_void,
    input: Cell<*mut Input>,
    deck: Cell<*mut Deck>,
    messages: Cell<*mut Channel>,
    graphics: Cell<*mut Device>,
    services: RefCell<Vec<Service>>,
    started: Cell<usize>,
    ready: Cell<usize>,
    phase: Cell<Phase>,
    core_active: Cell<bool>,
    lifecycle_busy: Cell<bool>,
    callback_active: Cell<bool>,
    startup_started_ns: Cell<u64>,
    startup_timeout_ns: u64,
    failure: Cell<Status>,
    guest_r4: Cell<*const ffi::R4Extensions>,
}
impl Runtime {
    fn log(&self, severity: u32, subsystem: &str, message: &str) -> Result<()> {
        self.write_log(severity, subsystem.as_bytes(), message.as_bytes())
    }
    fn write_log(&self, severity: u32, subsystem: &[u8], message: &[u8]) -> Result<()> {
        let named = (1..NAME_LIMIT).contains(&subsystem.len()) && subsystem.iter().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'));
        if !named || message.len() >= 768 {
            return Err(Status::Invalid);
        }
        let clean: Vec<u8> = message.iter().map(|&b| if b < 32 { b' ' } else { b }).collect();
        let head = format!("[{}][{severity}][", host::monotonic_ns());
        host::write(&join(&self.roots[LOG], b"runtime.log")?, &[head.as_bytes(), subsystem, b"] ", &clean, b"\n"].concat(), true)?;
        if let (Some(write), Ok(text)) = (self.diagnostics.write, CString::new(clean)) {
            let before = self.callback_active.replace(true);
            // SAFETY: the owner's callback with its data, valid for the life of the runtime.
            unsafe { write(self.diagnostics.user, severity, text.as_ptr()) };
            self.callback_active.set(before);
        }
        Ok(())
    }
    /// A callback of the owner is running, or one that must not be re-entered.
    fn in_callback(&self) -> bool {
        self.lifecycle_busy.get() || self.callback_active.get() || self.core_active.get()
    }
    /// Runs one step of the lifecycle, which cannot be entered again meanwhile.
    fn step(&self, allowed: bool, step: impl FnOnce(&Self) -> Result<()>) -> Result<()> {
        if self.in_callback() || !allowed {
            return Err(Status::Invalid);
        }
        self.lifecycle_busy.set(true);
        let result = step(self);
        self.lifecycle_busy.set(false);
        result
    }
    fn add(&self, service: Service) -> Result<()> {
        if self.in_callback() || self.phase.get() != Phase::Created {
            return Err(Status::Invalid);
        }
        let mut services = self.services.borrow_mut();
        if services.len() == SERVICE_LIMIT || services.iter().any(|s| s.name == service.name) {
            return Err(Status::Invalid);
        }
        services.push(service);
        Ok(())
    }
    fn service(&self, n: usize) -> Option<Service> {
        self.services.borrow().get(n).cloned()
    }
    /// Graphics first, then the started services in reverse. Each step is logged before it runs: a fault names its step.
    fn cleanup(&self) -> Result<()> {
        let mut result = Ok(());
        let graphics = self.graphics.get();
        if !graphics.is_null() {
            let _ = self.log(INFO, "lifecycle", "stop: draining the graphics device");
            // SAFETY: the device this runtime created and still owns.
            result = Status::check(unsafe { engine::fgo_device_drain(graphics) });
            let _ = self.log(INFO, "lifecycle", "stop: releasing the graphics device");
            // SAFETY: as above, for the last time.
            unsafe { engine::fgo_device_destroy(graphics) };
            self.graphics.set(null_mut());
        }
        while let Some(n) = self.started.get().checked_sub(1) {
            self.started.set(n);
            let _ = self.log(INFO, "lifecycle", &format!("stop: service {n}"));
            if let Some(s) = self.service(n) {
                // SAFETY: a service whose start succeeded, stopped once.
                unsafe { (s.stop)(s.user) };
            }
        }
        self.ready.set(0);
        result
    }
    fn fail(&self, status: Status) -> Status {
        let _ = self.cleanup();
        self.failure.set(status);
        self.phase.set(Phase::Failed);
        let _ = self.log(ERROR, "lifecycle", "startup failed; stopped successfully started services in reverse order");
        status
    }
    /// Unavailable = not ready yet.
    fn start_next(&self) -> Result<()> {
        if let Some(s) = self.service(self.started.get()) {
            // SAFETY: a callback of the owner's service.
            Status::check(unsafe { (s.start)(s.user) }).map_err(|e| self.fail(e))?;
            self.started.set(self.started.get() + 1);
        }
        Err(Status::Unavailable)
    }
    fn open_graphics(&self, backend: u32) -> Result<()> {
        let c = self.config.get();
        let desc = DeviceDesc {
            width: c.width,
            height: c.height,
            vertex_segment_bytes: 4 << 20,
            uniform_segment_bytes: 8 << 20,
            capture: self.capture,
            capture_user: self.capture_user,
            diagnostics: self.diagnostics,
        };
        let mut device = self.graphics.get();
        // SAFETY: a complete description; the device is this runtime's until `cleanup`.
        let made = Status::check(unsafe { engine::fgo_device_create(backend, &desc, &mut device) });
        self.graphics.set(device);
        made
    }
    fn make_running(&self) -> Result<()> {
        const OPENGL: u32 = 1;
        const VULKAN: u32 = 3;
        let backend = self.config.get().backend;
        if backend != 0 {
            let mut made = self.open_graphics(backend);
            /* No usable Vulkan 1.3 device: the session renders with OpenGL and says so; the configuration then names the
               renderer in use. FGO_RENDERER_FALLBACK=0 keeps the failure (validation runs). */
            if let Err(status) = made
                && cfg!(windows)
                && status != Status::Invalid
                && backend == VULKAN
                && std::env::var_os("FGO_RENDERER_FALLBACK").is_none_or(|v| v != "0")
            {
                let _ = self.log(ERROR, "graphics", &format!("Vulkan renderer unavailable (status {}, details above); rendering with OpenGL", status as u32));
                self.config.set(Config { backend: OPENGL, ..self.config.get() });
                made = self.open_graphics(OPENGL);
            }
            made.map_err(|e| self.fail(e))?;
        }
        self.phase.set(Phase::Running);
        self.log(INFO, "lifecycle", "services ready; runtime running").map_err(|e| self.fail(e))
    }
    fn start(&self) -> Result<()> {
        self.startup_started_ns.set(host::monotonic_ns());
        if self.startup_started_ns.get() == 0 {
            return Err(self.fail(Status::Unavailable));
        }
        self.phase.set(Phase::Starting);
        if self.services.borrow().is_empty() { self.make_running() } else { self.start_next() }
    }
    fn poll(&self) -> Result<()> {
        match self.phase.get() {
            Phase::Running => return Ok(()),
            Phase::Failed => return Err(self.failure.get()),
            Phase::Starting => {}
            _ => return Err(Status::Invalid),
        }
        let now = host::monotonic_ns();
        if now == 0 || now.checked_sub(self.startup_started_ns.get()).is_none_or(|spent| spent >= self.startup_timeout_ns) {
            return Err(self.fail(Status::Unavailable));
        }
        let s = self.service(self.ready.get()).ok_or(Status::Invalid)?;
        // SAFETY: a callback of the owner's service, which was started.
        match Status::check(unsafe { (s.ready)(s.user) }) {
            Err(Status::Unavailable) => return Err(Status::Unavailable),
            other => other.map_err(|e| self.fail(e))?,
        }
        self.ready.set(self.ready.get() + 1);
        if self.ready.get() == self.services.borrow().len() { self.make_running() } else { self.start_next() }
    }
    fn stop(&self) -> Result<()> {
        if self.phase.get() == Phase::Stopped {
            return Ok(());
        }
        self.phase.set(Phase::Stopping);
        let result = self.cleanup();
        self.phase.set(Phase::Stopped);
        let logged = self.log(if result.is_ok() { INFO } else { ERROR }, "lifecycle", "runtime stopped");
        result.and(logged)
    }
}
impl Drop for Runtime {
    fn drop(&mut self) {
        // SAFETY: made by `fgo_runtime_create`, lent to the owner until the runtime ends.
        unsafe {
            for (p, free) in [(self.input.get().cast(), free::<Input> as unsafe fn(*mut c_void)), (self.deck.get().cast(), free::<Deck>), (self.messages.get().cast(), free::<Channel>)] {
                free(p);
            }
        }
    }
}
unsafe fn free<T>(p: *mut c_void) {
    if !p.is_null() {
        // SAFETY: the caller's promise: from `Box::into_raw` of this type, once.
        drop(unsafe { Box::from_raw(p.cast::<T>()) });
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::host::{fgo_host_read, fgo_host_root, fgo_host_save_read, fgo_host_save_replace, fgo_host_write};

    /// `fgo_runtime_desc`.
    #[repr(C)]
    pub struct Desc {
        pub(crate) data_root: *const c_char,
        pub(crate) writable_root: *const c_char,
        pub(crate) config: Config,
        pub(crate) diagnostics: Diagnostics,
        pub(crate) capture: Capture,
        pub(crate) capture_user: *mut c_void,
        pub(crate) startup_timeout_ns: u64,
    }
    /// `fgo_service`.
    #[repr(C)]
    pub struct ServiceApi {
        name: *const c_char,
        user: *mut c_void,
        start: Option<unsafe extern "C" fn(*mut c_void) -> u32>,
        ready: Option<unsafe extern "C" fn(*mut c_void) -> u32>,
        stop: Option<unsafe extern "C" fn(*mut c_void)>,
    }
    /// `fgo_core_api`.
    #[repr(C)]
    pub struct Core {
        pub(crate) interface_version: u32,
        pub(crate) user: *mut c_void,
        pub(crate) boot: Option<unsafe extern "C" fn(*mut c_void, *const Runtime) -> u32>,
        pub(crate) step: Option<unsafe extern "C" fn(*mut c_void, *const Runtime, *mut u32) -> u32>,
        pub(crate) shutdown: Option<unsafe extern "C" fn(*mut c_void, *const Runtime)>,
    }
    /// `fgo_guest_r4_extensions` (guest_extensions.h): kept for the guest profile that owns it, never called here.
    #[repr(C)]
    pub struct R4Extensions {
        interface_version: u32,
        functions: [Option<unsafe extern "C" fn()>; 9],
    }

    unsafe fn text<'a>(p: *const c_char) -> Option<&'a [u8]> {
        // SAFETY: null or a C string, from the functions below.
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_bytes())
    }
    fn c_path(root: &[u8], relative: Option<&[u8]>) -> Result<CString> {
        CString::new(join(root, relative.ok_or(Status::Invalid)?)?).map_err(|_| Status::Invalid)
    }
    /// The canonical root, with the host's note of a refusal.
    unsafe fn root(path: *const c_char) -> Result<Vec<u8>> {
        let mut out = [0u8; host::PATH_BYTES];
        // SAFETY: null or a C string; the buffer has the size of the contract.
        match unsafe { fgo_host_root(path, out.as_mut_ptr().cast()) } {
            Status::Ok => Ok(CStr::from_bytes_until_nul(&out).map_err(|_| Status::Invalid)?.to_bytes().to_vec()),
            status => Err(status),
        }
    }

    /// # Safety
    /// Every function here: pointers are null or valid for what the header says, a runtime comes from
    /// `fgo_runtime_create` and all calls on it are on one thread.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_config_default(out: *mut Config) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            unsafe { out.write(Config::default()) };
        }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_config_parse(text: *const u8, bytes: u32, out: *mut Config) -> Status {
        if text.is_null() || out.is_null() || bytes > 4096 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { Config::parse(std::slice::from_raw_parts(text, bytes as usize)).ok_or(Status::Invalid).map(|c| out.write(c)).into() }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_config_load(data_root: *const c_char, relative: *const c_char, out: *mut Config) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            root(data_root)
                .and_then(|r| join(&r, text(relative).ok_or(Status::Invalid)?))
                .and_then(|path| host::read(&path, 4096))
                .and_then(|data| Config::parse(&data).ok_or(Status::Invalid))
                .map(|c| out.write(c))
                .into()
        }
    }
    unsafe fn at(r: *const Runtime, place: u32, relative: *const c_char) -> Result<CString> {
        // SAFETY: the promise of the functions below.
        unsafe { c_path(r.as_ref().and_then(|r| r.roots.get(place as usize)).ok_or(Status::Invalid)?, text(relative)) }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; `out` holds `capacity` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_read(r: *const Runtime, place: u32, relative: *const c_char, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe { at(r, place, relative).map_or_else(|e| e, |path| fgo_host_read(path.as_ptr(), out, capacity, bytes)) }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; `data` holds `bytes` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_write(r: *const Runtime, place: u32, relative: *const c_char, data: *const u8, bytes: u64) -> Status {
        if place as usize == DATA {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { at(r, place, relative).map_or_else(|e| e, |path| fgo_host_write(path.as_ptr(), data, bytes, 0)) }
    }
    /// # Safety
    /// See `fgo_runtime_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_save_read(r: *const Runtime, relative: *const c_char, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe { at(r, STATE as u32, relative).map_or_else(|e| e, |path| fgo_host_save_read(path.as_ptr(), out, capacity, bytes)) }
    }
    /// # Safety
    /// See `fgo_runtime_write`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_save_replace(r: *const Runtime, relative: *const c_char, data: *const u8, bytes: u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe { at(r, STATE as u32, relative).map_or_else(|e| e, |path| fgo_host_save_replace(path.as_ptr(), data, bytes)) }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_log(r: *const Runtime, severity: u32, subsystem: *const c_char, message: *const c_char) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (r.as_ref(), text(subsystem), text(message)) } {
            (Some(r), Some(subsystem), Some(message)) => r.write_log(severity, subsystem, message).into(),
            _ => Status::Invalid,
        }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_runtime_monotonic_ns() -> u64 {
        host::monotonic_ns()
    }
    unsafe fn create(d: &Desc) -> Result<Runtime> {
        // SAFETY: the caller's promise.
        let (data, writable) = unsafe { (root(d.data_root)?, root(d.writable_root)?) };
        if under(&writable, &data) || under(&data, &writable) {
            return Err(Status::Invalid);
        }
        host::directory(&data, false)?;
        let made = |name: &[u8]| join(&writable, name).and_then(|path| host::directory(&path, true).map(|()| path));
        let r = Runtime {
            roots: [data, made(b"state")?, made(b"cache")?, made(b"log")?],
            config: Cell::new(d.config),
            diagnostics: d.diagnostics,
            capture: d.capture,
            capture_user: d.capture_user,
            input: Cell::new(Box::into_raw(Box::default())),
            deck: Cell::new(Box::into_raw(Box::default())),
            messages: Cell::new(Box::into_raw(Channel::new())),
            graphics: Cell::new(null_mut()),
            services: RefCell::default(),
            started: Cell::new(0),
            ready: Cell::new(0),
            phase: Cell::new(Phase::Created),
            core_active: Cell::new(false),
            lifecycle_busy: Cell::new(false),
            callback_active: Cell::new(false),
            startup_started_ns: Cell::new(0),
            startup_timeout_ns: d.startup_timeout_ns,
            failure: Cell::new(Status::Ok),
            guest_r4: Cell::new(std::ptr::null()),
        };
        r.log(INFO, "runtime", "created explicit data/state/cache/log roots")?;
        Ok(r)
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_create(desc: *const Desc, out: *mut *mut Runtime) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match desc.as_ref().filter(|d| !out.is_null() && d.config.valid() && d.startup_timeout_ns != 0) {
                Some(desc) => create(desc).map(|r| out.write(Box::into_raw(Box::new(r)))).into(),
                None => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; the service's functions work until it is stopped.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_add_service(r: *const Runtime, service: *const ServiceApi) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(r), Some(s)) = (r.as_ref(), service.as_ref()) else { return Status::Invalid };
            match (text(s.name).filter(|n| (1..NAME_LIMIT).contains(&n.len())), s.start, s.ready, s.stop) {
                (Some(name), Some(start), Some(ready), Some(stop)) => r.add(Service { name: name.to_vec(), user: s.user, start, ready, stop }).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_start(r: *const Runtime) -> Status {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(Status::Invalid, |r| r.step(r.phase.get() == Phase::Created, Runtime::start).into())
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_poll(r: *const Runtime) -> Status {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(Status::Invalid, |r| r.step(true, Runtime::poll).into())
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_stop(r: *const Runtime) -> Status {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(Status::Invalid, |r| r.step(r.phase.get() != Phase::Stopping, Runtime::stop).into())
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; not used after a result other than Invalid and Unavailable-while-registered.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_destroy(r: *mut Runtime) -> Status {
        // SAFETY: the caller's promise; the reference ends before the box is taken back.
        unsafe {
            let Some(runtime) = r.as_ref().filter(|r| !r.in_callback() && r.phase.get() != Phase::Stopping) else { return Status::Invalid };
            if !runtime.guest_r4.get().is_null() {
                return Status::Unavailable; /* the guest profile's callbacks still use this runtime */
            }
            runtime.lifecycle_busy.set(true);
            let result = runtime.stop();
            drop(Box::from_raw(r));
            result.into()
        }
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_state(r: *const Runtime) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(Phase::Failed, |r| r.phase.get()) as u32
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; the result lives as long as the runtime.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_configuration(r: *const Runtime) -> *const Config {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(std::ptr::null(), |r| r.config.as_ptr())
    }
    /// # Safety
    /// See `fgo_runtime_configuration`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_input(r: *const Runtime) -> *mut Input {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(null_mut(), |r| r.input.get())
    }
    /// # Safety
    /// See `fgo_runtime_configuration`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_deck(r: *const Runtime) -> *mut Deck {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(null_mut(), |r| r.deck.get())
    }
    /// # Safety
    /// See `fgo_runtime_configuration`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_messages(r: *const Runtime) -> *mut Channel {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(null_mut(), |r| r.messages.get())
    }
    /// # Safety
    /// See `fgo_runtime_configuration`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_graphics(r: *const Runtime) -> *mut Device {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.filter(|r| r.phase.get() == Phase::Running).map_or(null_mut(), |r| r.graphics.get())
    }
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_guest_r4_extensions(r: *const Runtime) -> *const R4Extensions {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.map_or(std::ptr::null(), |r| r.guest_r4.get())
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; the table stays until it is unregistered with null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_register_guest_r4_extensions(r: *const Runtime, table: *const R4Extensions) -> Status {
        const VERSION: u32 = 4;
        // SAFETY: the caller's promise.
        unsafe {
            let Some(r) = r.as_ref().filter(|r| !r.lifecycle_busy.get() && !r.callback_active.get()) else { return Status::Invalid };
            if let Some(t) = table.as_ref() {
                if t.interface_version != VERSION || t.functions.iter().any(Option::is_none) {
                    return Status::Invalid;
                }
                let current = r.guest_r4.get();
                if r.phase.get() != Phase::Running || (!current.is_null() && current != table) {
                    return Status::Unavailable;
                }
            }
            r.guest_r4.set(table);
        }
        Status::Ok
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_runtime_guest_r5_sax_extensions(_: *const Runtime) -> *const c_void {
        std::ptr::null()
    }
    /// # Safety
    /// See `fgo_runtime_config_default`; the core's functions work with its data.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_runtime_execute(r: *const Runtime, core: *const Core, max_steps: u32, completed: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(runtime), Some(c)) = (r.as_ref(), core.as_ref()) else { return Status::Invalid };
            let (Some(boot), Some(step), Some(shutdown)) = (c.boot, c.step, c.shutdown) else { return Status::Invalid };
            if runtime.in_callback() || runtime.phase.get() != Phase::Running || c.interface_version != 1 || max_steps == 0 || completed.is_null() {
                return Status::Invalid;
            }
            runtime.core_active.set(true);
            let mut count = 0;
            let mut result = Status::check(boot(c.user, r));
            while result.is_ok() && count < max_steps {
                let mut next = 0;
                result = Status::check(step(c.user, r, &mut next));
                count += u32::from(result.is_ok());
                if next > 1 {
                    result = Err(Status::Invalid);
                }
                if next == 0 {
                    break;
                }
            }
            shutdown(c.user, r);
            runtime.core_active.set(false);
            completed.write(count);
            result.into()
        }
    }

    /// `fgo_guest_memory` (guest.h).
    #[repr(C)]
    pub struct GuestMemory {
        bytes: *mut u8,
        byte_count: u64,
        writable: u32,
    }
    /// Bounded access to an owned byte image.
    ///
    /// # Safety
    /// See `fgo_runtime_config_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_guest_span(memory: *const GuestMemory, offset: u64, bytes: u64, write: u32, out: *mut *mut u8) -> Status {
        // SAFETY: the caller's promise; the offset is inside the image.
        unsafe {
            let (Some(m), false) = (memory.as_ref(), out.is_null()) else { return Status::Invalid };
            let inside = offset.checked_add(bytes).is_some_and(|end| end <= m.byte_count);
            if write > 1 || m.writable > 1 || (m.byte_count != 0 && m.bytes.is_null()) || !inside || (write != 0 && m.writable == 0) {
                return Status::Invalid;
            }
            out.write(if m.bytes.is_null() { null_mut() } else { m.bytes.add(offset as usize) });
        }
        Status::Ok
    }
}
pub use ffi::{fgo_runtime_graphics, fgo_runtime_state};
/// `FGO_RUNTIME_RUNNING`.
pub const RUNNING: u32 = Phase::Running as u32;
