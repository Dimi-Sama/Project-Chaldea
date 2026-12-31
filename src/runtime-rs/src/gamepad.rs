//! Gamepad devices to the standard state of `game_input` (contract: `src/runtime/gamepad.h`): no bindings and no dead zone
//! here. SDL3 where it is linked in, else XInput on Windows.
use crate::{Status, blob::put_text, game_input::Pad};
use std::sync::atomic::{AtomicU8, Ordering::Relaxed};

const DEVICES: usize = 4;

/// `fgo_gamepad_info`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Info {
    polls: u64,
    connects: u64,
    disconnects: u64,
    connected: u32,
    slot: u32,
    backend: [u8; 16],
    device: [[u8; 32]; 2],
    kind: [u8; 24],
    vendor: u32,
    product: u32,
    devices: u32,
    zero: u32,
    switches: u64,
}
impl Info {
    fn name(&mut self, device: &[u8]) {
        put_text(self.device.as_flattened_mut(), device);
    }
}

/// What is printed on the gamepad that is used.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Family {
    Xbox,
    PlayStation,
    Nintendo,
}
static FAMILY: AtomicU8 = AtomicU8::new(0);
impl Family {
    /// By SDL's name of the kind. The others name none: they are taken for the usual one.
    fn of(kind: &[u8]) -> Self {
        match kind {
            [b'p', b's', b'3'..=b'5', ..] => Self::PlayStation,
            [b's', b'w', b'i', b't', b'c', b'h', ..] | [b'j', b'o', b'y', b'c', b'o', b'n', ..] => Self::Nintendo,
            _ => Self::Xbox,
        }
    }
    /// Of the gamepad that was polled last.
    #[cfg_attr(not(feature = "engine"), allow(dead_code))]
    pub fn now() -> Self {
        match FAMILY.load(Relaxed) {
            _ if cfg!(fgo_ps5) => Self::PlayStation,
            1 => Self::PlayStation,
            2 => Self::Nintendo,
            _ => Self::Xbox,
        }
    }
}

/// A deliberate input: a button, a stick beyond half its travel, a trigger beyond half. Not a number counts as idle.
fn active(p: &Pad) -> bool {
    let beyond = |x: f32, y: f32| x * x + y * y > 0.25;
    p.connected != 0 && (p.buttons != 0 || beyond(p.left_x, p.left_y) || beyond(p.right_x, p.right_y) || p.left_trigger > 0.5 || p.right_trigger > 0.5)
}
/// `fgo_gamepad_arbiter`: one player, several gamepads. The one in use stays until it is idle and another one is used; one
/// that disappears is reported for one step, so what it held is released, before another is taken.
#[repr(C)]
#[derive(Default)]
pub struct Arbiter {
    /// Device index + 1, 0 = none.
    active: u32,
    switches: u64,
}
impl Arbiter {
    fn step(&mut self, devices: &[Pad; DEVICES]) -> Option<usize> {
        let current = (self.active as usize).checked_sub(1);
        if current.is_some_and(|i| i >= DEVICES) {
            return None;
        }
        if current.is_some_and(|i| devices[i].connected == 0) {
            self.active = 0;
            return None;
        }
        let busy = (0..DEVICES).find(|&i| Some(i) != current && active(&devices[i]));
        let chosen = match (current, busy) {
            (None, busy) => busy.or_else(|| devices.iter().position(|d| d.connected != 0))?,
            (Some(i), Some(other)) if !active(&devices[i]) => {
                self.switches += 1;
                other
            }
            (Some(i), _) => i,
        };
        self.active = chosen as u32 + 1;
        Some(chosen)
    }
}
fn stick(raw: i16) -> f32 {
    f32::from(raw) / if raw < 0 { 32768.0 } else { 32767.0 }
}
/// `XINPUT_GAMEPAD` to the standard state; its +y is up already.
fn from_xinput(raw: u16, triggers: [u8; 2], sticks: [i16; 4]) -> Pad {
    /* XInput's bit n is the standard button: d-pad up, down, left, right, start, back, thumbs, shoulders, guide, A B X Y */
    const BUTTONS: [Option<u32>; 16] = {
        const fn b(n: u32) -> Option<u32> {
            Some(n)
        }
        [b(11), b(12), b(13), b(14), b(6), b(4), b(7), b(8), b(9), b(10), b(5), None, b(0), b(1), b(2), b(3)]
    };
    let buttons = BUTTONS.iter().enumerate().filter(|(i, _)| raw >> i & 1 != 0).filter_map(|(_, &b)| b).fold(0, |all, b| all | 1 << b);
    let [left_x, left_y, right_x, right_y] = sticks.map(stick);
    let [left_trigger, right_trigger] = triggers.map(|t| f32::from(t) / 255.0);
    Pad { connected: 1, buttons, left_x, left_y, right_x, right_y, left_trigger, right_trigger }
}

enum Backend {
    None,
    /// The program itself says what the gamepad does: tests and labelled validation runs.
    Controlled(Pad),
    #[cfg(windows)]
    XInput(xinput::XInput),
    #[cfg(feature = "sdl3")]
    Sdl(sdl::Sdl),
    /// A backend of another translation unit (`gamepad_private.h`).
    Other(ffi::Ops, *mut std::ffi::c_void),
}
/// `fgo_gamepad`.
pub struct Gamepad {
    backend: Backend,
    info: Info,
}
impl Gamepad {
    fn new(name: &[u8], backend: Backend) -> Self {
        let mut info = Info::default();
        put_text(&mut info.backend, name);
        Self { backend, info }
    }
    fn none() -> Self {
        Self::new(b"none", Backend::None)
    }
    fn sdl3() -> Result<Self, Status> {
        #[cfg(feature = "sdl3")]
        return sdl::Sdl::open().map(|s| Self::new(b"sdl3", Backend::Sdl(s))).ok_or(Status::Unavailable);
        #[cfg(not(feature = "sdl3"))]
        Err(Status::Unavailable)
    }
    fn xinput() -> Result<Self, Status> {
        #[cfg(windows)]
        return xinput::XInput::open().map(|x| Self::new(b"xinput", Backend::XInput(x))).ok_or(Status::Unavailable);
        #[cfg(not(windows))]
        Err(Status::Unavailable)
    }
    /// The console's own (`src/platform/ps4/gamepad_ps4.c`).
    #[cfg(fgo_ps5)]
    fn best() -> Self {
        unsafe extern "C" {
            fn fgo_gamepad_create_ps4(out: *mut *mut Gamepad) -> Status;
        }
        let mut made = std::ptr::null_mut();
        // SAFETY: a place for the answer, which `fgo_gamepad_create_impl` made as a box.
        match unsafe { fgo_gamepad_create_ps4(&mut made) } {
            // SAFETY: as above.
            Status::Ok => unsafe { *Box::from_raw(made) },
            _ => Self::none(),
        }
    }
    #[cfg(not(fgo_ps5))]
    fn best() -> Self {
        Self::sdl3().or_else(|_| Self::xinput()).unwrap_or_else(|_| Self::none())
    }
    fn named(name: &[u8]) -> Result<Self, Status> {
        match name {
            b"auto" => Ok(Self::best()),
            b"none" => Ok(Self::none()),
            b"sdl3" => Self::sdl3(),
            b"xinput" => Self::xinput(),
            _ => Err(Status::Invalid),
        }
    }
    #[cfg_attr(not(windows), allow(unused_variables))]
    fn poll(&mut self, now_ns: u64) -> Pad {
        let info = &mut self.info;
        let state = match &mut self.backend {
            Backend::None => Pad::default(),
            Backend::Controlled(state) => *state,
            #[cfg(windows)]
            Backend::XInput(x) => x.poll(now_ns, info),
            #[cfg(feature = "sdl3")]
            Backend::Sdl(s) => s.poll(info),
            Backend::Other(ops, user) => ops.poll(*user, now_ns, info),
        };
        info.polls += 1;
        let connected = u32::from(state.connected != 0);
        info.connects += u64::from(connected > info.connected);
        if connected < info.connected {
            info.disconnects += 1;
            info.device[0][0] = 0;
            info.kind[0] = 0;
            (info.vendor, info.product) = (0, 0);
        }
        if connected != 0 && matches!(self.backend, Backend::Controlled(_)) && info.device[0][0] == 0 {
            info.name(b"controlled gamepad");
        }
        info.connected = connected;
        FAMILY.store(Family::of(&info.kind) as u8, Relaxed);
        state
    }
}
impl Drop for Gamepad {
    fn drop(&mut self) {
        if let Backend::Other(ops, user) = &self.backend {
            ops.destroy(*user);
        }
    }
}

#[cfg(windows)]
mod xinput {
    use super::*;
    use std::ffi::{CStr, c_char, c_void};

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryExA(name: *const c_char, file: *mut c_void, flags: u32) -> *mut c_void;
        fn GetProcAddress(library: *mut c_void, name: *const c_char) -> *mut c_void;
        fn FreeLibrary(library: *mut c_void) -> i32;
    }
    /// `XINPUT_STATE`.
    #[repr(C)]
    #[derive(Default)]
    struct Raw {
        packet: u32,
        buttons: u16,
        triggers: [u8; 2],
        sticks: [i16; 4],
    }
    type GetState = unsafe extern "system" fn(u32, *mut Raw) -> u32;

    /// The system's XInput: the first connected of its four slots.
    pub struct XInput {
        library: *mut c_void,
        get_state: GetState,
        slot: Option<u32>,
        next_probe_ns: Option<u64>,
    }
    impl XInput {
        pub fn open() -> Option<Self> {
            const SYSTEM32: u32 = 0x800;
            const NAMES: [&CStr; 3] = [c"xinput1_4.dll", c"xinput1_3.dll", c"xinput9_1_0.dll"];
            // SAFETY: C strings; a library of the system folder only.
            let library = NAMES.iter().map(|n| unsafe { LoadLibraryExA(n.as_ptr(), std::ptr::null_mut(), SYSTEM32) }).find(|l| !l.is_null())?;
            // SAFETY: a library that is loaded; XInputGetState has this signature in every version of it.
            unsafe {
                let found = GetProcAddress(library, c"XInputGetState".as_ptr());
                if found.is_null() {
                    FreeLibrary(library);
                    return None;
                }
                Some(Self { library, get_state: std::mem::transmute::<*mut c_void, GetState>(found), slot: None, next_probe_ns: None })
            }
        }
        fn read(&self, slot: u32) -> Option<Pad> {
            let mut raw = Raw::default();
            // SAFETY: the function of the loaded library, a slot below four.
            (unsafe { (self.get_state)(slot, &mut raw) } == 0).then(|| from_xinput(raw.buttons, raw.triggers, raw.sticks))
        }
        pub fn poll(&mut self, now_ns: u64, info: &mut Info) -> Pad {
            const PROBE_NS: u64 = 1_000_000_000;
            if let Some(slot) = self.slot {
                if let Some(state) = self.read(slot) {
                    return state;
                }
                /* unplugged or asleep: say so, and look for one again right away */
                (self.slot, self.next_probe_ns) = (None, None);
            }
            /* asking an empty slot is slow on some systems: about once a second */
            if self.next_probe_ns.is_some_and(|next| now_ns < next) {
                return Pad::default();
            }
            self.next_probe_ns = Some(now_ns.wrapping_add(PROBE_NS));
            let Some((slot, state)) = (0..4).find_map(|slot| Some((slot, self.read(slot)?))) else { return Pad::default() };
            self.slot = Some(slot);
            info.slot = slot;
            info.name(format!("XInput controller {slot}").as_bytes());
            state
        }
    }
    impl Drop for XInput {
        fn drop(&mut self) {
            // SAFETY: loaded in `open`, not used after this.
            unsafe { FreeLibrary(self.library) };
        }
    }
}

#[cfg(feature = "sdl3")]
mod sdl {
    use super::*;
    use crate::sdl3::*;
    use std::ffi::{CStr, c_char};

    #[derive(Clone, Copy)]
    struct Device {
        id: u32,
        pad: *mut SdlGamepad,
    }
    /// SDL as a device library only: no window, renderer, audio or main loop of it.
    pub struct Sdl {
        devices: [Option<Device>; DEVICES],
        arbiter: Arbiter,
        /// The device whose name is in the info block.
        reported: Option<usize>,
    }
    impl Sdl {
        pub fn open() -> Option<Self> {
            /* SDL pumps its device notifications on its own thread, reports devices whatever window has the focus (the
               layer above decides what focus means) and installs no signal handler. */
            // SAFETY: plain calls with C strings.
            unsafe {
                SDL_SetMainReady();
                SDL_SetHint(c"SDL_JOYSTICK_THREAD".as_ptr(), c"1".as_ptr());
                SDL_SetHint(c"SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS".as_ptr(), c"1".as_ptr());
                SDL_SetHint(NO_SIGNAL_HANDLERS.as_ptr(), c"1".as_ptr());
                SDL_InitSubSystem(INIT_GAMEPAD).then_some(Self { devices: [None; DEVICES], arbiter: Arbiter::default(), reported: None })
            }
        }
        /// Takes devices that appeared, into slots empty before this poll: the arbiter then always sees a disconnect.
        fn adopt(&mut self) {
            let mut count = 0;
            // SAFETY: SDL gives `count` ids, freed below, or null.
            unsafe {
                let ids = SDL_GetGamepads(&mut count);
                if ids.is_null() {
                    return;
                }
                for &id in std::slice::from_raw_parts(ids, count.max(0) as usize) {
                    if self.devices.iter().flatten().any(|d| d.id == id) {
                        continue;
                    }
                    let Some(empty) = self.devices.iter_mut().find(|d| d.is_none()) else { break };
                    let pad = SDL_OpenGamepad(id);
                    *empty = (!pad.is_null()).then_some(Device { id, pad });
                }
                SDL_free(ids.cast());
            }
        }
        pub fn poll(&mut self, info: &mut Info) -> Pad {
            /* keep SDL's queue from growing; with an SDL window, the other events are the window's */
            // SAFETY: plain calls.
            unsafe {
                SDL_PumpEvents();
                if SDL_WasInit(INIT_VIDEO) != 0 { SDL_FlushEvents(0x600, 0x700 - 1) } else { SDL_FlushEvents(0, 0xffff) }
            }
            self.adopt();
            let mut states = [Pad::default(); DEVICES];
            for (slot, state) in self.devices.iter_mut().zip(&mut states) {
                let Some(d) = slot else { continue };
                // SAFETY: a gamepad this backend opened and has not closed.
                unsafe {
                    if SDL_GamepadConnected(d.pad) {
                        *state = read(d.pad);
                    } else {
                        SDL_CloseGamepad(d.pad);
                        *slot = None;
                    }
                }
            }
            let chosen = self.arbiter.step(&states);
            info.devices = self.devices.iter().flatten().count() as u32;
            info.switches = self.arbiter.switches;
            if let Some((i, d)) = chosen.filter(|_| chosen != self.reported).and_then(|i| Some((i, self.devices[i]?))) {
                // SAFETY: as above; SDL's texts are null or C strings.
                unsafe {
                    let text = |p: *const c_char, other: &'static CStr| if p.is_null() || *p == 0 { other } else { CStr::from_ptr(p) };
                    info.name(text(SDL_GetGamepadName(d.pad), c"SDL gamepad").to_bytes());
                    put_text(&mut info.kind, text(SDL_GetGamepadStringForType(SDL_GetGamepadType(d.pad)), c"unknown").to_bytes());
                    info.vendor = SDL_GetGamepadVendor(d.pad).into();
                    info.product = SDL_GetGamepadProduct(d.pad).into();
                }
                info.slot = i as u32;
            }
            self.reported = chosen;
            chosen.map_or_else(Pad::default, |i| states[i])
        }
    }
    /// SDL's first fifteen buttons are the standard ones in the same order, by position. Its sticks grow downwards.
    ///
    /// # Safety
    /// `pad` is open.
    unsafe fn read(pad: *mut SdlGamepad) -> Pad {
        // SAFETY: the caller's promise.
        let axis = |n| unsafe { SDL_GetGamepadAxis(pad, n) };
        let trigger = |n| f32::from(axis(n).max(0)) / 32767.0;
        Pad {
            connected: 1,
            // SAFETY: the caller's promise.
            buttons: (0..15).filter(|&n| unsafe { SDL_GetGamepadButton(pad, n) }).fold(0, |all, n| all | 1 << n),
            left_x: stick(axis(0)),
            left_y: -stick(axis(1)),
            right_x: stick(axis(2)),
            right_y: -stick(axis(3)),
            left_trigger: trigger(4),
            right_trigger: trigger(5),
        }
    }
    impl Drop for Sdl {
        fn drop(&mut self) {
            // SAFETY: opened by this backend, not used after this.
            unsafe {
                for d in self.devices.iter().flatten() {
                    SDL_CloseGamepad(d.pad);
                }
                SDL_QuitSubSystem(INIT_GAMEPAD);
            }
        }
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::ffi::{CStr, c_char, c_void};

    /// `fgo_gamepad_impl_ops`.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Ops {
        poll: Option<unsafe extern "C" fn(*mut c_void, u64, *mut Info, *mut Pad)>,
        destroy: Option<unsafe extern "C" fn(*mut c_void)>,
    }
    impl Ops {
        pub fn poll(&self, user: *mut c_void, now_ns: u64, info: &mut Info) -> Pad {
            let mut state = Pad::default();
            if let Some(poll) = self.poll {
                // SAFETY: the backend's own function and data (gamepad_private.h).
                unsafe { poll(user, now_ns, info, &mut state) };
            }
            state
        }
        pub fn destroy(&self, user: *mut c_void) {
            if let Some(destroy) = self.destroy {
                // SAFETY: as above, once.
                unsafe { destroy(user) };
            }
        }
    }
    /// # Safety
    /// `out` is null or writable.
    unsafe fn give(made: impl FnOnce() -> Result<Gamepad, Status>, out: *mut *mut Gamepad) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            made().map(|pad| out.write(Box::into_raw(Box::new(pad)))).into()
        }
    }
    /// # Safety
    /// Every function here: pointers are null or valid, a gamepad is from one of the create functions.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_none(out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(|| Ok(Gamepad::none()), out) }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_controlled(out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(|| Ok(Gamepad::new(b"controlled", Backend::Controlled(Pad::default()))), out) }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`; `user` is what the functions of `ops` expect.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_impl(backend: *const c_char, ops: *const Ops, user: *mut c_void, out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match ops.as_ref().filter(|o| o.poll.is_some() && o.destroy.is_some() && !backend.is_null() && !user.is_null()) {
                Some(ops) => give(|| Ok(Gamepad::new(CStr::from_ptr(backend).to_bytes(), Backend::Other(*ops, user))), out),
                None => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[cfg(windows)]
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_xinput(out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(Gamepad::xinput, out) }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_sdl3(out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(Gamepad::sdl3, out) }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_gamepad_sdl3_available() -> i32 {
        cfg!(feature = "sdl3").into()
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_default(out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(|| Ok(Gamepad::best()), out) }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`; `name` is null or a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_create_named(name: *const c_char, out: *mut *mut Gamepad) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(|| if name.is_null() { Err(Status::Invalid) } else { Gamepad::named(CStr::from_ptr(name).to_bytes()) }, out) }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_controlled_set(pad: *mut Gamepad, state: *const Pad) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (pad.as_mut().map(|p| &mut p.backend), state.as_ref()) } {
            (Some(Backend::Controlled(current)), state) => {
                *current = state.filter(|s| s.connected != 0).copied().unwrap_or_default();
                Status::Ok
            }
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_poll(pad: *mut Gamepad, now_ns: u64, out: *mut Pad) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(pad), false) = (pad.as_mut(), out.is_null()) else { return Status::Invalid };
            out.write(pad.poll(now_ns));
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_get_info(pad: *const Gamepad, out: *mut Info) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(pad), false) = (pad.as_ref(), out.is_null()) else { return Status::Invalid };
            out.write(pad.info);
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`; the gamepad is not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_destroy(pad: *mut Gamepad) {
        if !pad.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(pad) });
        }
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_state_active(state: *const Pad) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { state.as_ref() }.is_some_and(active).into()
    }
    /// # Safety
    /// See `fgo_gamepad_create_none`; `devices` holds four states.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_gamepad_arbiter_step(arbiter: *mut Arbiter, devices: *const [Pad; DEVICES], out: *mut Pad) -> i32 {
        // SAFETY: the caller's promise.
        unsafe {
            let chosen = arbiter.as_mut().zip(devices.as_ref()).filter(|_| !out.is_null()).and_then(|(a, d)| Some((a.step(d)?, d)));
            if !out.is_null() {
                out.write(chosen.map_or_else(Pad::default, |(i, d)| Pad { connected: 1, ..d[i] }));
            }
            chosen.map_or(-1, |(i, _)| i as i32)
        }
    }
    /// # Safety
    /// `out` is null or writable.
    #[unsafe(no_mangle)]
    #[rustfmt::skip]
    pub unsafe extern "C" fn fgo_gamepad_from_xinput(buttons: u16, left_trigger: u8, right_trigger: u8, left_x: i16, left_y: i16, right_x: i16, right_y: i16, out: *mut Pad) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            unsafe { out.write(from_xinput(buttons, [left_trigger, right_trigger], [left_x, left_y, right_x, right_y])) };
        }
    }
}
