//! What is shown over the game (contract: `src/guest/boot/executor/guest_layer.h`): the settings menu with the FPS counter and
//! the PC's menu, their life, what the settings change while the game runs, and the numbers of every image.
//!
//! The overlay calls back while it handles an event: no borrow of the state is held over a call to it.
use super::{
    controls::{Controls, ffi as controls},
    places::{Place, Reader},
    scale::{Choice, Now},
};
use crate::{
    Status,
    drs_controller::mode_name,
    engine::Pointer,
    game_input::Bindings,
    overlay::{Counters, Frame, Overlay, Stats, Target, ffi as settings},
    pc_frontend::view::{self as menu, Shared as FrontEnd},
    settings_store::{DISPLAY, FSR1, Key, Settings, ffi as store},
};
use std::{
    cell::{Cell, OnceCell},
    ffi::{CStr, CString, c_char, c_int, c_void},
    fmt::Arguments,
    mem::MaybeUninit,
    ptr::{from_ref, null, null_mut},
};

const IMAGE: u64 = 0x1_4000_0000;
/// The renderer's internal size, its own controller's last scale, and its TAA switch.
const INTERNAL: [u64; 2] = [IMAGE + 0x1cb_0a48, IMAGE + 0x1cb_0a4c];
const OWN_SCALE: u64 = IMAGE + 0x1c5_0ab8;
const TAA: u64 = IMAGE + 0x1c1_52cc;
/// `FGO_UNAVAILABLE`
const UNAVAILABLE: u32 = Status::Unavailable as u32;
/// The image at which a session has proven its settings.
const STEADY: u64 = 600;

/// `fgo_layer_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    report: unsafe extern "C" fn(*const c_char),
    passes: unsafe extern "C" fn() -> u32,
    presents: unsafe extern "C" fn() -> u64,
    now: unsafe extern "C" fn() -> u64,
    date: unsafe extern "C" fn() -> u64,
    pace: unsafe extern "C" fn(*mut u64) -> u32,
    read: unsafe extern "C" fn(u64, *mut c_void, u32) -> u32,
    mode: unsafe extern "C" fn(*mut [u32; 2]) -> u32,
    scale: unsafe extern "C" fn(*mut Now),
    select: unsafe extern "C" fn(*const Choice, *const c_char),
    volume: unsafe extern "C" fn(u32) -> u32,
    window: unsafe extern "C" fn(u32) -> u32,
    upscale: unsafe extern "C" fn(u32, u32, u32),
    show: unsafe extern "C" fn(*const Frame, *mut Target) -> u32,
    touch: unsafe extern "C" fn(*const Pointer),
    can_leave: unsafe extern "C" fn() -> u32,
    leave: unsafe extern "C" fn(),
    menu: unsafe extern "C" fn(*const c_char, *const c_char) -> *mut FrontEnd,
    draw_menu: unsafe extern "C" fn(u64, u32, u32, u32, *mut Frame),
    quit: unsafe extern "C" fn(),
    ui_event: unsafe extern "C" fn(u32),
    controls: *mut Controls,
    overlay: *mut *mut Overlay,
    frontend: *mut *mut FrontEnd,
    bindings: *const Bindings,
    enabled: *const c_char,
    settings: *const c_char,
    config: *const c_char,
    notice: *const c_char,
    statistics: *const c_char,
    quit_label: *const c_char,
    vulkan: u32,
    master: u32,
    screens: u32,
}
// SAFETY (all of them): `fgo_layer_create`'s caller promises that the host's functions can be called, and that its pointers
// lead to what the header says; an overlay or a front end is there as long as its pointer is not null.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn report(&self, line: &str) {
        let line = CString::new(line).unwrap_or_default();
        unsafe { (self.report)(line.as_ptr()) }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn presents(&self) -> u64 {
        unsafe { (self.presents)() }
    }
    fn now(&self) -> u64 {
        unsafe { (self.now)() }
    }
    /// 0 when it cannot be read.
    fn get32(&self, at: u64) -> u32 {
        let mut bytes = [0; 4];
        if unsafe { (self.read)(at, bytes.as_mut_ptr().cast(), 4) } != 0 { u32::from_le_bytes(bytes) } else { 0 }
    }
    /// Where the game can be touched now.
    fn places(&self) -> Vec<Place> {
        let checked = |at: u64, to: &mut [u8]| unsafe { (self.read)(at, to.as_mut_ptr().cast(), to.len() as u32) } != 0;
        // SAFETY: only for the nodes of a table of the game, whose owner was read and known by its class; the game's main
        // thread, which is this one, is the only one that changes it, and the game's memory is this process's.
        let quick = |at: u64, to: &mut [u8]| {
            unsafe { std::ptr::copy_nonoverlapping(at as *const u8, to.as_mut_ptr(), to.len()) };
            true
        };
        Reader(&checked, &quick).all()
    }
    fn mode(&self) -> Option<[u32; 2]> {
        let mut mode = [0; 2];
        unsafe { (self.mode)(&mut mode) != 0 }.then_some(mode)
    }
    fn scale(&self) -> Now {
        let mut now = Now::default();
        unsafe { (self.scale)(&mut now) };
        now
    }
    fn select(&self, s: &Settings, why: &CStr) {
        let choice = Choice { mode: s[Key::RenderScale], fps: s[Key::DrsTargetFps], percent: [s[Key::DrsMin], s[Key::DrsMax]] };
        unsafe { (self.select)(&choice, why.as_ptr()) }
    }
    fn quit(&self) {
        unsafe { (self.quit)() }
    }
    fn window(&self, mode: u32) -> u32 {
        unsafe { (self.window)(mode) }
    }
    fn overlay(&self) -> Option<*mut Overlay> {
        Some(unsafe { *self.overlay }).filter(|o| !o.is_null())
    }
    fn frontend(&self) -> Option<*mut FrontEnd> {
        Some(unsafe { *self.frontend }).filter(|f| !f.is_null())
    }
    fn close_overlay(&self) {
        unsafe { settings::fgo_overlay_destroy(self.overlay.replace(null_mut())) }
    }
    fn close_frontend(&self) {
        unsafe { menu::fgo_frontend_destroy(self.frontend.replace(null_mut())) }
    }
    /// The PC's screens are windows of the game: they need no layers.
    fn own_windows(&self) -> bool {
        self.screens == 1
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// A path or a text of the environment; an empty one is none.
///
/// # Safety
/// `p` is null or a C string.
unsafe fn given(p: *const c_char) -> Option<CString> {
    // SAFETY: the caller's promise.
    (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_owned()).filter(|t| !t.is_empty())
}
fn pointer(text: Option<&CString>) -> *const c_char {
    text.map_or(null(), |t| t.as_ptr())
}
/// The number that the text starts with, as `atof` finds it.
fn seconds(text: &str) -> f64 {
    let text = text.trim_start();
    (1..=text.len()).rev().filter_map(|n| text.get(..n)?.parse().ok()).next().unwrap_or(0.0)
}
#[cfg(windows)]
fn platform() -> &'static CStr {
    c"Windows (x86-64)"
}
#[cfg(target_os = "android")]
fn platform() -> &'static CStr {
    c"Android (ARM64)"
}
#[cfg(fgo_ps5)]
fn platform() -> &'static CStr {
    c"PlayStation 5"
}
#[cfg(not(any(windows, target_os = "android", fgo_ps5)))]
fn platform() -> &'static CStr {
    let product = std::fs::read("/sys/class/dmi/id/product_name").unwrap_or_default();
    match () {
        () if product.starts_with(b"Galileo") => c"Steam Deck OLED (Linux)",
        () if product.starts_with(b"Jupiter") => c"Steam Deck LCD (Linux)",
        () => c"Linux (x86-64)",
    }
}

/// `fgo_layer`
pub struct Layer {
    host: Host,
    ini: Option<CString>,
    cfg: Option<CString>,
    /// What the log is told when it is open.
    summary: OnceCell<String>,
    /// What the device told about the last image.
    target: Cell<Option<Target>>,
    /// The device puts layers over the image; without that the settings menu is a window of the game.
    layers: Cell<bool>,
    /// The size of the main 3D pass is wanted.
    measure: Cell<bool>,
    /// The end of the last image, in ticks.
    last_end: Cell<u64>,
    /// The settings of this session are accepted.
    confirmed: Cell<bool>,
    /// A gamepad goes from button to button in the game's menus (not with `FGO_MENU_PAD=0`).
    menu_pad: bool,
    /// Seconds between two lines of statistics, and when the next one is due.
    every: f64,
    next_ns: Cell<u64>,
    /// What is in use now.
    volume: Cell<u32>,
    window: Cell<u32>,
    upscaler: Cell<[u32; 3]>,
}
fn upscaler(s: &Settings) -> [u32; 3] {
    [Key::Upscaler, Key::UpscalerQuality, Key::UpscalerSharpness].map(|k| s[k])
}
impl Layer {
    /// # Safety
    /// See `Host`.
    unsafe fn new(host: Host) -> Self {
        // SAFETY: the texts are null or C strings.
        let [ini, cfg, enabled, statistics] = [host.settings, host.config, host.enabled, host.statistics].map(|p| unsafe { given(p) });
        Self {
            host,
            ini,
            cfg,
            summary: OnceCell::new(),
            target: Cell::new(None),
            // The menu that is not wanted is known by its layers from here to `open`.
            layers: Cell::new(enabled.is_none_or(|v| v.as_bytes() != b"0")),
            measure: Cell::new(false),
            last_end: Cell::new(0),
            confirmed: Cell::new(false),
            menu_pad: std::env::var_os("FGO_MENU_PAD").is_none_or(|v| v != "0"),
            every: statistics.map_or(0.0, |v| seconds(&v.to_string_lossy())),
            next_ns: Cell::new(0),
            volume: Cell::new(100),
            window: Cell::new(0),
            upscaler: Cell::new([0; 3]),
        }
    }
    /// Before the window's events are asked for; the log is not open yet. `self` stays where it is: the overlay calls it.
    fn open(&self) {
        let host = &self.host;
        let mut initial = Settings::default();
        // SAFETY: C strings or null; no other thread changes the environment while the game is prepared.
        let invalid = unsafe { store::fgo_settings_session(&mut initial, pointer(self.ini.as_ref()), pointer(self.cfg.as_ref())) };
        let summary = |text: String| _ = self.summary.set(text);
        if !self.layers.replace(true) {
            host.select(&initial, c"session settings");
            return summary("disabled (FGO_OVERLAY=0): the game runs without the in-game menu and counter".into());
        }
        let with_menu = host.master != 0;
        let desc = settings::Desc {
            ini_path: pointer(self.ini.as_ref()),
            cfg_path: pointer(self.cfg.as_ref()),
            platform: platform().as_ptr(),
            build: if host.vulkan != 0 { c"Project Chaldea (Vulkan)" } else { c"Project Chaldea (OpenGL)" }.as_ptr(),
            notice: host.notice,
            quit_label: host.quit_label,
            session_note: null(),
            bindings: host.bindings,
            upscalers_available: (host.vulkan != 0).into(),
            initial,
            host: calls::all(from_ref(self).cast_mut().cast(), with_menu),
        };
        // SAFETY: the description lives through the call, and `self` as long as the overlay; the slots are the host's.
        unsafe {
            let overlay = settings::fgo_overlay_create(&desc);
            host.overlay.write(overlay);
            if with_menu {
                if host.own_windows() {
                    settings::fgo_overlay_set_menu_external(overlay, 1);
                }
                host.frontend.write((host.menu)(platform().as_ptr(), c"PORTABLE runtime, Vulkan".as_ptr()));
            }
        }
        host.select(&initial, c"session settings");
        self.volume.set(initial[Key::Volume]);
        self.upscaler.set(upscaler(&initial));
        let window = initial[Key::DisplayMode];
        if window != 0 {
            self.window.set(window);
            host.window(window);
        }
        let shown = |path: &Option<CString>, none: &str| path.as_ref().map_or(none.into(), |p| p.to_string_lossy().into_owned());
        // SAFETY: the host's controls.
        let steps = unsafe { controls::fgo_controls_steps(host.controls) };
        summary(format!(
            "ready; settings file={} launcher config={} invalid values={invalid}; render scale={} fps overlay={} volume={} window={window} platform={}; \
             validation script steps={steps}",
            shown(&self.ini, "(none: not saved)"),
            shown(&self.cfg, "(none)"),
            mode_name(initial[Key::RenderScale]),
            initial[Key::FpsOverlay],
            initial[Key::Volume],
            platform().to_string_lossy(),
        ));
    }
    /// The player changed a setting that does not wait for the next start.
    fn apply(&self, s: &Settings, what: u32) {
        let host = &self.host;
        host.select(s, c"in-game settings");
        let volume = s[Key::Volume];
        if self.volume.replace(volume) != volume {
            // SAFETY: see `Host`.
            let status = unsafe { (host.volume)(volume) };
            say!(host, "portable.audio volume {volume}% (in-game settings), device status {status}");
        }
        let window = s[Key::DisplayMode];
        if what == DISPLAY && self.window.replace(window) != window {
            let status = host.window(window);
            say!(host, "portable.window mode {window} (in-game settings): status {status}");
        }
        // The renderer changes a temporal upscaler at once; FSR 1, which scales the finished image, is chosen at the start.
        let (new, old) = (upscaler(s), self.upscaler.get());
        if host.vulkan != 0 && new[0] != FSR1 && old[0] != FSR1 && new != old {
            self.upscaler.set(new);
            let [upscaler, quality, sharpness] = new;
            // SAFETY: see `Host`.
            unsafe { (host.upscale)(upscaler, quality, sharpness) };
            say!(host, "portable.upscaler live request: upscaler {upscaler} quality {quality} sharpness {sharpness} (in-game settings) pass={}", host.passes());
        }
    }
    fn draw_menu(&self, now: u64, frame: *mut Frame) {
        let [w, h] = self.target.get().map_or([0; 2], |t| t.view);
        // SAFETY: see `Host`; the frame is the caller's.
        unsafe { (self.host.draw_menu)(now, self.layers.get().into(), w, h, frame) }
    }
    fn statistics(&self, overlay: *mut Overlay, begin: u64, frequency: u64) -> Stats {
        let (host, last) = (&self.host, self.last_end.get());
        let mut s = Stats { now_ns: host.now(), ..Stats::default() };
        // SAFETY: see `Host`.
        s.fps_cap = unsafe { (host.pace)(&mut s.sim_passes) };
        s.render_passes = host.presents();
        if last != 0 && begin > last {
            s.work_ms = ((begin - last) as f64 * 1000.0 / frequency as f64) as f32;
        }
        s.render = self.target.get().map_or([0; 2], |t| t.frame);
        // The advanced counter and the settings' page of the same name show the renderer's state.
        // SAFETY: the overlay is there.
        self.measure.set(unsafe { settings::fgo_overlay_advanced_telemetry(overlay) != 0 || settings::fgo_overlay_menu_open(overlay) != 0 });
        if self.measure.get() {
            s.internal = INTERNAL.map(|at| host.get32(at));
            s.drs_scale = Some(f32::from_bits(host.get32(OWN_SCALE))).filter(|f| (0.05..=4.0).contains(f)).unwrap_or(0.0);
            s.taa = (host.get32(TAA) != 0).into();
            let now = host.scale();
            s.vp3d = now.view;
            (s.drs_mode, s.drs_branch, s.drs_reason) = (now.mode, now.branch, now.reason);
            (s.drs_used, s.drs_game, s.drs_target_fps) = (now.used, now.game, now.target_fps);
            [s.gpu_busy_ms, s.gpu_span_ms] = now.gpu;
            if let Some(mode) = host.mode() {
                ([s.mode_main, s.mode_sub], s.mode_valid) = (mode, 1);
            }
        }
        s
    }
    /// The counter's own lines, for a benchmark: measured by what the player sees.
    fn tell(&self, overlay: *mut Overlay, s: &Stats) {
        if self.every > 0.0 && s.now_ns >= self.next_ns.get() {
            self.next_ns.set(s.now_ns.wrapping_add((self.every * 1e9) as u64));
            let mut text = [0; 1500];
            // SAFETY: the overlay is there, and the text writable.
            unsafe { settings::fgo_overlay_describe(overlay, text.as_mut_ptr(), text.len()) };
            let text = String::from_utf8_lossy(text.split(|c| *c == 0).next().unwrap_or_default());
            // SAFETY: see `Host`.
            self.host.report(&format!("[perf] t={} present={} {text}", unsafe { (self.host.date)() }, s.render_passes));
        }
    }
    /// For the study of a screen (`FGO_PLACES_LOG=1`): where it can be touched, each time that changes.
    fn tell_places(&self) {
        thread_local!(static LAST: std::cell::RefCell<(bool, u64, Vec<String>)> =
            std::cell::RefCell::new((std::env::var_os("FGO_PLACES_LOG").is_some(), 0, Vec::new())));
        LAST.with_borrow_mut(|(on, next, last)| {
            let now = self.host.presents();
            /* a battle has nothing of it, and would fill the log */
            if !*on || now < *next || self.host.mode() == Some([2, 8]) {
                return;
            }
            *next = now + 30;
            let from = std::time::Instant::now();
            let places = self.host.places();
            let took = from.elapsed().as_micros();
            let new: Vec<String> = places.iter().map(|p| format!("{:?}", (p.kind, p.layer, p.corners.map(|c| c as i32), p.id, &p.name))).collect();
            if new != *last {
                say!(self.host, "portable.places present={now} mode={:?} count={} took={took}us", self.host.mode(), new.len());
                new.iter().for_each(|line| say!(self.host, "portable.place {line}"));
                *last = new;
            }
        });
    }
    /// The buttons of the game's menus, for a gamepad: ten times a second, outside battles.
    fn show_places(&self, overlay: *mut Overlay) {
        const MENUS: u32 = 2;
        const BATTLE: u32 = 8;
        let host = &self.host;
        // SAFETY (both): the overlay is there, and no other borrow of it.
        if !self.menu_pad || !unsafe { (*overlay).wants_places() } || host.presents() % 6 != 0 {
            return;
        }
        let places = host.mode().filter(|[main, sub]| *main == MENUS && *sub != BATTLE).map(|_| host.places());
        unsafe { (*overlay).set_places(places.as_deref()) };
    }
    /// Before an image.
    fn present(&self, begin: u64, frequency: u64) {
        let host = &self.host;
        self.tell_places();
        if host.overlay().is_some() || host.frontend().is_some() {
            // SAFETY: the host's controls.
            unsafe { controls::fgo_controls_script(host.controls) };
        }
        let mut frame = MaybeUninit::<Frame>::zeroed();
        let Some(overlay) = host.overlay() else {
            // The device has no layers: the PC's screens are windows of the game.
            if host.frontend().is_some() {
                self.draw_menu(host.now(), frame.as_mut_ptr());
            }
            return;
        };
        let stats = self.statistics(overlay, begin, frequency);
        let target = self.target.get();
        // SAFETY: the overlay is there; the rest lives through the call.
        unsafe { settings::fgo_overlay_present(overlay, &stats, target.as_ref().map_or(null(), from_ref), frame.as_mut_ptr()) };
        if host.frontend().is_some() {
            self.draw_menu(stats.now_ns, frame.as_mut_ptr());
        }
        self.show_places(overlay);
        self.tell(overlay, &stats);
        if !self.layers.get() {
            return;
        }
        let mut seen = MaybeUninit::<Target>::zeroed();
        // SAFETY: see `Host`; a target is numbers, for which zeros are good.
        match unsafe { (host.show)(frame.as_ptr(), seen.as_mut_ptr()) } {
            0 => self.target.set(Some(unsafe { seen.assume_init() })),
            UNAVAILABLE => self.without_layers(overlay),
            _ => {}
        }
    }
    /// The device (the old OpenGL one) puts nothing over the image: what cannot be seen takes no input.
    fn without_layers(&self, overlay: *mut Overlay) {
        let host = &self.host;
        // SAFETY (all of them): the overlay and the front end are there.
        if host.frontend().is_some() && host.own_windows() && unsafe { settings::fgo_overlay_menu_external(overlay) } != 0 {
            self.layers.set(false);
            unsafe {
                settings::fgo_overlay_set_layers_available(overlay, 0);
                settings::fgo_overlay_set_renderer(overlay, c"OpenGL".as_ptr());
            }
            host.report("PC front end: drawn by the game's own windows; the settings menu is the game's option window (no overlay counter on this backend).");
            return say!(
                host,
                "portable.overlay this graphics backend composites no layers: the settings menu is drawn as the game's am2d option window; \
                 the FPS counter and the virtual touch pointer are off"
            );
        }
        say!(
            host,
            "portable.overlay this graphics backend draws no overlay: menu, counter and pointer are off for the session; input goes to the game as before"
        );
        host.close_overlay();
        let Some(frontend) = host.frontend() else { return };
        if host.own_windows() {
            host.report("PC front end: drawn by the game's own windows; the settings menu (overlay) is not available on this graphics backend.");
            unsafe { menu::fgo_frontend_set_settings_available(frontend, 0) };
            say!(host, "portable.frontend kept without the overlay compositor: its screens are the game's am2d windows (FGO_PC_UI=am2d); no settings menu");
        } else {
            // No Master can be chosen: the game ends instead of waiting at its title for ever.
            host.close_frontend();
            host.quit();
            host.report("PC front end: this graphics backend cannot draw the main menu (Vulkan renderer needed); the game closes.");
            say!(host, "portable.frontend unavailable: no overlay compositor on this backend; quit requested");
        }
    }
    /// After an image. Settings that waited for this start are accepted once the session has gone on for a while.
    fn shown(&self, end: u64) {
        self.last_end.set(end);
        if let (Some(ini), STEADY, false) = (&self.ini, self.host.presents(), self.confirmed.get()) {
            self.confirmed.set(true);
            // SAFETY: a C string.
            unsafe { store::fgo_settings_confirm(ini.as_ptr()) };
            say!(self.host, "portable.settings steady state at present {STEADY}: a pending restart trial (if any) is accepted");
        }
    }
    fn end(&self, returned: bool) {
        let Some(overlay) = self.host.overlay() else { return };
        let mut n = Counters::default();
        // SAFETY: the overlay is there.
        unsafe { settings::fgo_overlay_get_counters(overlay, &mut n) };
        say!(
            self.host,
            "portable.overlay menu opened {} times, {} menu drawings, {} counter drawings, {} virtual touches ({} moves), {} pad frames held back, \
             {} saves ({} failed)",
            n.menu_opens,
            n.menu_redraws,
            n.fps_redraws,
            n.touch_taps,
            n.touch_moves,
            n.pad_frames_held_back,
            n.saves,
            n.save_errors
        );
        if let (Some(ini), false, true) = (&self.ini, self.confirmed.get(), returned) {
            // SAFETY: a C string.
            unsafe { store::fgo_settings_clean_exit(ini.as_ptr()) };
        }
    }
}
impl Drop for Layer {
    fn drop(&mut self) {
        if self.host.overlay().is_some() {
            // SAFETY: the device forgets the overlay's pixels before they go.
            unsafe { (self.host.show)(null(), null_mut()) };
            self.host.close_overlay();
        }
        self.host.close_frontend();
    }
}

/// What the settings menu asks. `user` is the layer, which lives longer than the overlay.
mod calls {
    use super::*;

    pub fn all(user: *mut c_void, menu: bool) -> settings::Host {
        settings::Host {
            user,
            apply: Some(apply),
            touch: Some(touch),
            release_game_input: Some(release),
            quit: Some(quit),
            // Offered where the game's own End Game button is live, which is then pressed for the player.
            can_return_to_menu: menu.then_some(can_leave as _),
            return_to_menu: menu.then_some(leave as _),
            ui_event: menu.then_some(cue as _),
        }
    }
    // SAFETY (all of them): the overlay gives back its owner's pointer, and valid events and settings; for the host's
    // functions see `Host`.
    unsafe fn of<'a>(user: *mut c_void) -> &'a Layer {
        unsafe { &*user.cast_const().cast() }
    }
    unsafe extern "C" fn apply(user: *mut c_void, s: *const Settings, what: u32) {
        unsafe { of(user).apply(&*s, what) }
    }
    unsafe extern "C" fn touch(user: *mut c_void, event: *const Pointer) {
        unsafe { (of(user).host.touch)(event) }
    }
    unsafe extern "C" fn release(user: *mut c_void) {
        unsafe { controls::fgo_controls_release(of(user).host.controls) }
    }
    unsafe extern "C" fn quit(user: *mut c_void) {
        let host = unsafe { &of(user).host };
        host.quit();
        say!(host, "portable.quit requested from the in-game settings menu");
    }
    unsafe extern "C" fn can_leave(user: *mut c_void) -> c_int {
        unsafe { (of(user).host.can_leave)() as c_int }
    }
    unsafe extern "C" fn leave(user: *mut c_void) {
        let host = unsafe { &of(user).host };
        unsafe { (host.leave)() };
        say!(host, "portable.frontend.return_to_menu requested from the settings menu: the game's End Game button is pressed next pass={}", host.passes());
    }
    unsafe extern "C" fn cue(user: *mut c_void, event: u32) {
        unsafe { (of(user).host.ui_event)(event) }
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// Every function here: a layer is null or from `fgo_layer_create`, and used by the game's main thread alone. The host is
    /// null or keeps the header's promises as long as the layer.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_create(host: *const Host) -> *mut Layer {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(host) = host.as_ref() else { return null_mut() };
            let layer = Box::into_raw(Box::new(Layer::new(*host)));
            (*layer).open();
            layer
        }
    }
    /// # Safety
    /// See `fgo_layer_create`; the layer is not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_destroy(l: *mut Layer) {
        if !l.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(l) });
        }
    }
    /// # Safety
    /// See `fgo_layer_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_started(l: *const Layer) {
        // SAFETY: the caller's promise.
        if let Some(l) = unsafe { l.as_ref() } {
            say!(l.host, "portable.overlay {}", l.summary.get().map_or("", String::as_str));
        }
    }
    /// # Safety
    /// See `fgo_layer_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_present(l: *const Layer, begin: u64, frequency: u64) -> u32 {
        // SAFETY: the caller's promise.
        let Some(l) = (unsafe { l.as_ref() }) else { return 0 };
        l.present(begin, frequency);
        l.measure.get().into()
    }
    /// # Safety
    /// See `fgo_layer_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_shown(l: *const Layer, end: u64) {
        // SAFETY: the caller's promise.
        if let Some(l) = unsafe { l.as_ref() } {
            l.shown(end);
        }
    }
    /// # Safety
    /// See `fgo_layer_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_over(l: *const Layer) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { l.as_ref() }.is_none_or(|l| l.layers.get()).into()
    }
    /// # Safety
    /// See `fgo_layer_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_layer_end(l: *const Layer, returned: u32) {
        // SAFETY: the caller's promise.
        if let Some(l) = unsafe { l.as_ref() } {
            l.end(returned != 0);
        }
    }
}
