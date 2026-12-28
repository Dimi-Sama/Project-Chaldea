//! The size of the game's 3D scenes, and its TAA switch (contract: `src/guest/boot/executor/guest_scale.h`; how the game
//! chooses, and why the size is put on a grid, is in `guest_scale.inc`).
use super::eh::machine::{Cpu, Machine, R8, R9, RDX};
use crate::{
    drs_controller::{CUSTOM, Config, NATIVE, ORIGINAL, QUALITY, State, mode_name, reason_name},
    graphics::{latest_gpu_frame, latest_request, latest_temporal},
    vulkan::descriptors::G,
};
use std::{
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
};

const IMAGE: u64 = 0x1_4000_0000;
const IMAGE_SIZE: u64 = 0x203_9000;
/// Four settings of the scene that is drawn: flags (1: this one counts, 2: another size than 1) and a fixed value.
const SCENE: u64 = IMAGE + 0x1c5_10a0;
/// The last stage of an image; its anti-aliasing settings.
const POST: u64 = IMAGE + 0x1ca_fe78;
const AA: u64 = 0xd18;
const TAA_BIT: u32 = 2;
/// Where the game waits for its own controller's answer.
const AUTOMATIC: u64 = IMAGE + 0x69_3f16;
/// The function that draws the main 3D pass.
const MAIN_PASS: u32 = 0xb9_64d0;
/// What of the image is compared by the viewport probe.
const GLOBALS: (u64, usize) = (0x1b0_0000, 0x20_0000);

/// `fgo_scale_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    now_ns: unsafe extern "C" fn() -> u64,
    passes: unsafe extern "C" fn() -> u32,
    function: unsafe extern "C" fn(u64) -> u32,
    request: unsafe extern "C" fn(u32, u32, u32),
}
// SAFETY (all of them): `fgo_scale_create`'s caller promises that the host's functions can be called.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn now(&self) -> u64 {
        unsafe { (self.now_ns)() }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn function(&self, at: u64) -> u32 {
        unsafe { (self.function)(at) }
    }
    fn request(&self, r: &Request) {
        unsafe { (self.request)(r.upscaler, r.quality, r.sharpness) }
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// `fgo_scale_screen`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Screen {
    rate: u32,
    size: [u32; 2],
}
/// `fgo_scale_choice`
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
pub struct Choice {
    pub mode: u32,
    pub fps: u32,
    pub percent: [u32; 2],
}
/// `fgo_scale_state`
#[repr(C)]
#[derive(Default)]
pub struct Now {
    pub mode: u32,
    pub reason: u32,
    pub branch: u32,
    pub used: f32,
    pub game: f32,
    pub target_fps: f32,
    pub gpu: [f32; 2],
    pub view: [u32; 2],
}

/// An address of the image as the reports write them.
fn place(at: u64) -> u64 {
    if at.wrapping_sub(IMAGE) < IMAGE_SIZE { at - IMAGE } else { at }
}
fn environment(name: &str) -> Option<Vec<u8>> {
    std::env::var_os(name).map(std::ffi::OsString::into_encoded_bytes)
}
fn is(name: &str, value: &str) -> bool {
    environment(name).is_some_and(|v| v == value.as_bytes())
}

/// One upscaler asked for by `FGO_UPSCALER_SCHEDULE`, when the game reaches `pass`.
struct Request {
    pass: u32,
    upscaler: u32,
    quality: u32,
    sharpness: u32,
}
/// `pass:upscaler:quality[:sharpness];...`; what is not that is left out.
fn schedule(text: &str) -> Vec<Request> {
    text.split(';')
        .filter_map(|step| {
            let numbers: Vec<u32> = step.split(':').map_while(|n| n.trim().parse().ok()).take(4).collect();
            let [pass, upscaler, quality, ref rest @ ..] = numbers[..] else { return None };
            Some(Request { pass, upscaler, quality, sharpness: rest.first().copied().unwrap_or(0) })
        })
        .collect()
}
/// The bit of `Temporal::available` of an upscaler of the settings.
fn offered(upscaler: u32) -> u32 {
    match upscaler {
        2 => 2,
        3 => 4,
        4 => 8,
        _ => 0,
    }
}

/// Whether the game's own TAA runs. It never does by itself; a temporal upscaler reads its jitter, velocity and depth.
struct Taa {
    want: bool,
    /// What the setting alone wants.
    setting: bool,
    /// The bit was set here, not by the game.
    forced: bool,
    post: u64,
    lines: u32,
    request: u32,
}
impl Taa {
    fn new() -> Self {
        let name = if environment("FGO_TAA").is_some() { "FGO_TAA" } else { "FGO_AA" };
        let setting = ["1", "native", "on", "true"].into_iter().any(|v| is(name, v)) && !is("FGO_TAA_SWITCH", "0");
        let upscaler = ["fsr2", "dlss", "fsr"].into_iter().any(|v| is("FGO_VK_UPSCALER", v)) && latest_temporal().available & 14 != 0;
        Self { want: setting || upscaler, setting, forced: false, post: 0, lines: 0, request: 0 }
    }
    fn apply(&mut self, host: &Host, m: Machine) {
        let request = latest_request();
        if request.generation != 0 && request.generation != self.request {
            self.request = request.generation;
            let bit = offered(request.upscaler);
            self.want = if latest_temporal().available & bit != 0 { true } else { self.setting };
            let state = if self.want { "set" } else { "left to the TAA setting" };
            say!(host, "portable.taa: live upscaler request {} (upscaler {}): the TAA bit is {state}", request.generation, request.upscaler);
        }
        let post: u64 = m.memory.get(POST);
        if post == 0 {
            return;
        }
        let at = post + AA;
        let flags = u32::from(m.memory.get::<u8>(at));
        let on = flags & TAA_BIT != 0;
        if post != self.post && self.lines < 8 {
            self.lines += 1;
            self.post = post;
            let [weight, sharpness] = [4, 8].map(|o| G(f32::from_bits(m.memory.get(at + o)).into()));
            let game = if on { "on" } else { "off" };
            let ours = if self.want { "the TAA bit is set (a temporal upscaler, or the TAA setting FGO_TAA=native)" } else { "left to the game" };
            say!(
                host,
                "portable.taa: post-process AA settings at {post:x}: flags {flags:x} (TAA {game} by the game), current-frame weight {weight}, sharpness {sharpness}; {ours}"
            );
        }
        if self.want != on && (self.want || self.forced) {
            m.memory.set(at, (flags ^ TAA_BIT) as u8);
            self.forced = self.want;
        }
    }
}

/// What is read from the environment at the first frame.
struct Session {
    taa: Taa,
    requests: std::collections::VecDeque<Request>,
    /// Off: `FGO_DRS_EXACT_SCALE=0` (diagnostics).
    grid: bool,
}
impl Session {
    fn new(host: &Host) -> Self {
        let requests = environment("FGO_UPSCALER_SCHEDULE").map(|v| schedule(&String::from_utf8_lossy(&v))).unwrap_or_default();
        if !requests.is_empty() {
            say!(host, "portable.upscaler schedule (QA): {} live requests", requests.len());
        }
        Self { taa: Taa::new(), requests: requests.into(), grid: !is("FGO_DRS_EXACT_SCALE", "0") }
    }
}

/// `FGO_VIEWPORT_PROBE=1` (diagnostics): where the 3D passes' size comes from.
#[derive(Default)]
struct Probe {
    seen: Vec<(u64, u32, u32)>,
    /// The width of the main pass at first, and what the image's data was then.
    first: Option<(u32, Vec<u32>)>,
    compared: bool,
}
impl Probe {
    fn look(&mut self, host: &Host, m: Machine, caller: u64, [w, h]: [u32; 2]) {
        if self.seen.len() >= 512 {
            return;
        }
        let function = host.function(caller);
        if !self.seen.contains(&(caller, w, h)) {
            self.seen.push((caller, w, h));
            let (x, y, pass) = (m.general(RDX) as u32, m.general(R8) as u32, host.passes());
            say!(host, "portable.viewport_probe caller={:x} fn={function:x} x={x} y={y} w={w} h={h} pass={pass}", place(caller));
        }
        if function != MAIN_PASS || self.compared {
            return;
        }
        let now = (0..GLOBALS.1 as u64 / 4).map(|i| m.memory.get::<u32>(IMAGE + GLOBALS.0 + 4 * i));
        let Some((first, before)) = &self.first else {
            self.first = Some((w, now.collect()));
            return;
        };
        if w == *first {
            return;
        }
        self.compared = true;
        let of_note = |a: u32, b: u32| {
            let scale = |v: u32| (0.05..=4.0).contains(&f32::from_bits(v));
            scale(a) || scale(b) || [a, b].contains(&w) || [a, b].contains(first) || a == 720 || b == 480
        };
        for (i, (&a, b)) in before.iter().zip(now).enumerate().filter(|(_, (a, b))| **a != *b && of_note(**a, *b)).take(300) {
            let (at, [old, new]) = (GLOBALS.0 + 4 * i as u64, [a, b].map(|v| G(f32::from_bits(v).into())));
            say!(host, "portable.viewport_probe.diff rva={at:x} old={a:08x} new={b:08x} float {old} -> {new}");
        }
    }
}

/// `fgo_scale`
pub struct Scale {
    host: Host,
    choice: Choice,
    /// The next frame takes over a new choice.
    configured: bool,
    controller: Option<State>,
    session: Option<Session>,
    /// The scene's setting: 0 off, 1 a fixed value, 2 automatic, 3 none seen.
    branch: u32,
    game: f32,
    used: f32,
    target_fps: f32,
    gpu: [f32; 2],
    last_ns: u64,
    interval_ms: f32,
    lines: u32,
    preset: f32,
    questions: u32,
    view: [u32; 2],
    /// Who sets viewports, and whether for the main 3D pass.
    callers: Vec<(u64, bool)>,
    probe: Option<Option<Probe>>,
}
impl Scale {
    /// The mode that decides. The game's own controller is made for 60 images a second.
    fn rule(&self, at: &Screen) -> u32 {
        if self.choice.mode == ORIGINAL && at.rate != 0 { QUALITY } else { self.choice.mode }
    }
    fn select(&mut self, choice: &Choice, why: Option<&CStr>) {
        let choice = Choice { mode: if choice.mode <= CUSTOM { choice.mode } else { ORIGINAL }, ..*choice };
        let same = if choice.mode == CUSTOM { choice == self.choice } else { choice.mode == self.choice.mode };
        if self.configured && same {
            return;
        }
        (self.choice, self.configured) = (choice, false);
        if let Some(why) = why {
            let (mode, why, pass) = (mode_name(choice.mode), why.to_string_lossy(), self.host.passes());
            say!(self.host, "portable.render_scale {mode} ({why}, pass {pass})");
        }
    }
    /// The controller for the present choice.
    fn configure(&mut self, at: &Screen) -> State {
        let mode = self.rule(at);
        let fps = match (self.choice.fps, at.rate) {
            (custom @ 1.., _) if mode == CUSTOM => custom,
            (_, 0) => 60,
            (_, rate) => rate,
        };
        self.target_fps = fps as f32;
        let [low, high] = self.choice.percent.map(|p| p as f32 / 100.0);
        let config = Config::of(mode, self.target_fps, low, high);
        let mut state = State::new(config);
        /* a new mode keeps the picture where it is */
        if let Some(kept) = self.controller.take().map(|c| c.scale).filter(|k| (config.min_scale..=config.max_scale).contains(k)) {
            state.scale = kept;
        }
        let who = match mode {
            ORIGINAL => "the original decides (its controller only where the scene's render settings select it, 1.0 elsewhere)",
            NATIVE => "1.0 in every scene without a fixed scene value",
            _ => "the portable controller decides from the GPU busy time",
        };
        let (name, ms) = (mode_name(mode), 1000.0 / self.target_fps * config.gpu_share);
        say!(
            self.host,
            "portable.drs mode {name}: {who}; frame target {fps} FPS, GPU target {ms:.2} ms, scale {:.3}..{:.3}",
            config.min_scale,
            config.max_scale
        );
        state
    }
    /// The size that the renderer's upscaler wants for its preset, while it is ready.
    fn preset(&mut self) -> Option<f32> {
        const RATIOS: [f32; 6] = [0.0, 1.0, 1.0 / 1.5, 1.0 / 1.7, 0.5, 1.0 / 3.0];
        let upscaler = latest_temporal();
        let quality = upscaler.quality;
        if upscaler.state != 1 || upscaler.kind == 0 || !(1..=5).contains(&quality) {
            return None;
        }
        let own = upscaler.optimal_scale;
        let scale = if own > 0.0 && own <= 1.0 { own } else { RATIOS[quality as usize] };
        if scale != self.preset {
            self.preset = scale;
            let label = CStr::from_bytes_until_nul(&upscaler.label).unwrap_or_default().to_string_lossy();
            let source = if own > 0.0 { "the SDK's optimal render size" } else { "the published ratio" };
            say!(self.host, "portable.upscaler: {label}, preset {quality}: 3D scale {scale:.4} of the output in every scene without its own value ({source})");
        }
        Some(scale)
    }
    fn frame(&mut self, m: Machine, at: &Screen) {
        let host = self.host;
        let session = self.session.get_or_insert_with(|| Session::new(&host));
        let pass = host.passes();
        while let Some(request) = session.requests.pop_front_if(|r| pass >= r.pass) {
            host.request(&request);
            let Request { upscaler, quality, sharpness, .. } = request;
            say!(host, "portable.upscaler schedule: live request upscaler {upscaler} quality {quality} sharpness {sharpness} at pass {pass}");
        }
        session.taa.apply(&host, m);
        let grid = session.grid;
        let mut controller = match self.controller.take_if(|_| self.configured) {
            Some(controller) => controller,
            None => self.configure(at),
        };
        self.configured = true;

        let now = host.now();
        if self.last_ns != 0 {
            self.interval_ms = (now.wrapping_sub(self.last_ns) as f64 / 1e6) as f32;
            /* the game loads, or the player is in the menu */
            if self.interval_ms > 500.0 {
                controller.reset();
            }
        }
        self.last_ns = now;

        let setting = |i: u64| -> (u32, f32) { (m.memory.get(SCENE + 8 * i), f32::from_bits(m.memory.get(SCENE + 8 * i + 4))) };
        let slot = (0..4).find(|i| setting(*i).0 & 1 != 0).unwrap_or(3);
        let (flags, value) = setting(slot);
        let game = f32::from_bits(m.vector(6) as u32);
        let branch = match flags & 2 != 0 {
            false => 0,
            true if value > 0.0 => 1,
            true => 2,
        };
        if branch != self.branch {
            let what = ["off (1.0)", "fixed value", "automatic (the original's controller)"][branch as usize];
            say!(host, "portable.drs scene setting: {what} (slot {slot} flags {flags:x} value {}; game scale {game:.3}) pass {pass}", G(value.into()));
            if self.branch != 3 {
                controller.reset();
            }
            self.branch = branch;
        }
        self.game = game;
        let (number, busy, span) = latest_gpu_frame();
        if number != 0 {
            self.gpu = [busy, span];
        }

        let mut scale = game;
        if branch != 1 {
            match self.rule(at) {
                ORIGINAL => {}
                NATIVE => scale = 1.0,
                _ => scale = controller.step(number, busy, self.interval_ms),
            }
            scale = self.preset().unwrap_or(scale);
        }
        /* A size that is no whole number of pixels leaves a row that no pass wrote: it goes on the image's own grid, with a
        little more, so that cutting off and rounding give the same. */
        if grid && scale > 0.0 && scale < 0.9995 && !at.size.contains(&0) {
            let [mut a, mut b] = at.size;
            while b != 0 {
                (a, b) = (b, a % b);
            }
            let steps = a as f32;
            let exact = ((scale * steps + 0.5).floor() + 0.01) / steps;
            if exact > 0.0 && exact < 1.0 {
                scale = exact;
            }
        }
        if scale != game {
            m.set_vector(6, scale.to_bits().into());
        }
        if (scale - self.used).abs() > 0.0005 && self.lines < 600 {
            self.lines += 1;
            let (used, interval, why) = (self.used, self.interval_ms, reason_name(controller.reason));
            let (average, target) = (controller.gpu_ms_avg, 1000.0 / controller.cfg.target_fps * controller.cfg.gpu_share);
            say!(
                host,
                "portable.drs scale {used:.3} -> {scale:.3} ({why}) gpu busy {busy:.2} ms avg {average:.2} span {span:.2} interval {interval:.2} target {target:.2}; game {game:.3} pass {pass}"
            );
        }
        self.used = scale;
        self.controller = Some(controller);
    }
    /// Whether the game's controller was answered here: where another one decides, it never runs beside it.
    fn answer(&mut self, m: Machine, at: &Screen) -> bool {
        let caller: u64 = m.memory.get(m.stack());
        let question = self.questions;
        self.questions = question.wrapping_add(1);
        if question < 8 || question.is_multiple_of(600) {
            let (gpu, target) = (m.general(RDX), m.general(R8));
            say!(self.host, "portable.drs controller input gpu_ns={gpu} target_ns={target} call={question} return={:x}", place(caller));
        }
        let rule = self.rule(at);
        if rule == ORIGINAL || caller != AUTOMATIC {
            return false;
        }
        let scale = if rule == NATIVE { 1.0 } else { self.used };
        m.set_vector(0, scale.to_bits().into());
        m.set_stack(m.stack() + 8);
        true
    }
    fn viewport(&mut self, m: Machine, measure: bool) {
        let probe = self.probe.get_or_insert_with(|| is("FGO_VIEWPORT_PROBE", "1").then(Probe::default));
        if !measure && probe.is_none() {
            return;
        }
        let caller: u64 = m.memory.get(m.stack());
        let size = [m.general(R9) as u32, m.memory.get(m.stack() + 0x28)];
        if measure {
            /* the few that call do so in every image */
            let main = match self.callers.iter().find(|c| c.0 == caller) {
                Some(known) => known.1,
                None => {
                    let main = self.host.function(caller) == MAIN_PASS;
                    if self.callers.len() < 16 {
                        self.callers.push((caller, main));
                    }
                    main
                }
            };
            if main {
                self.view = size;
            }
        }
        if let Some(probe) = probe {
            probe.look(&self.host, m, caller, size);
        }
    }
}

mod exports {
    use super::*;

    /// # Safety
    /// The host's functions are what `guest_scale.h` says, until `fgo_scale_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_create(host: *const Host) -> *mut Scale {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Scale {
            host,
            choice: Choice { mode: ORIGINAL, fps: 0, percent: [60, 100] },
            configured: false,
            controller: None,
            session: None,
            branch: 3,
            game: 1.0,
            used: 1.0,
            target_fps: 60.0,
            gpu: [0.0; 2],
            last_ns: 0,
            interval_ms: 0.0,
            lines: 0,
            preset: -1.0,
            questions: 0,
            view: [0; 2],
            callers: Vec::new(),
            probe: None,
        }))
    }
    /// # Safety
    /// `scale` is from `fgo_scale_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_destroy(scale: *mut Scale) {
        if !scale.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(scale) });
        }
    }
    /// # Safety
    /// `scale` is from `fgo_scale_create`, used by one thread (so for all that follow); `why` is a C string or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_select(scale: *mut Scale, choice: *const Choice, why: *const c_char) {
        // SAFETY: the caller's.
        unsafe { (*scale).select(&*choice, (!why.is_null()).then(|| CStr::from_ptr(why))) }
    }
    /// # Safety
    /// See `fgo_scale_select`; `cpu` is the calling thread's state, in the function that the header names.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_frame(scale: *mut Scale, cpu: *mut Cpu, at: *const Screen) {
        // SAFETY: the caller's.
        unsafe { (*scale).frame(Machine::new(cpu), &*at) }
    }
    /// # Safety
    /// See `fgo_scale_frame`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_controller(scale: *mut Scale, cpu: *mut Cpu, at: *const Screen) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*scale).answer(Machine::new(cpu), &*at).into() }
    }
    /// # Safety
    /// See `fgo_scale_frame`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_viewport(scale: *mut Scale, cpu: *mut Cpu, measure: u32) {
        // SAFETY: the caller's.
        unsafe { (*scale).viewport(Machine::new(cpu), measure != 0) }
    }
    /// # Safety
    /// See `fgo_scale_select`; `out` can be written.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_scale_get(scale: *const Scale, at: *const Screen, out: *mut Now) {
        // SAFETY: the caller's.
        unsafe {
            let s = &*scale;
            let reason = s.controller.as_ref().map_or(0, |c| c.reason);
            let now = Now { mode: s.rule(&*at), reason, branch: s.branch, used: s.used, game: s.game, target_fps: s.target_fps, gpu: s.gpu, view: s.view };
            out.write(now);
        }
    }
}
