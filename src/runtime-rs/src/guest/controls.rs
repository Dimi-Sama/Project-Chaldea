//! The player's keys, pointer and gamepad on their way (contract: `src/guest/boot/executor/guest_controls.h`): to the PC's menu,
//! the settings menu over the game, or the game's own record of its controls.
//!
//! The overlay asks for `release` while it handles an event: no borrow of the state is held over a call to it.
use crate::{
    Status,
    engine::{HostEvent, Pointer, TYPED},
    game_input::{Frame, Input, Pad, ffi as keys, pad},
    overlay::{Overlay, ffi as settings},
    pc_frontend::view::{self as menu, Shared as FrontEnd},
    portable::{PointerInput, ffi as record},
};
use std::{
    cell::{Cell, OnceCell},
    ffi::{CString, c_char, c_void},
    fmt::Arguments,
    ptr::{from_ref, null},
};

/// Keys: down, up, and what the window tells about itself.
const KEY_DOWN: u32 = 1;
const KEY_UP: u32 = 2;
const FOCUS_LOST: u32 = 3;
const FOCUS_GAINED: u32 = 4;
/// `FGO_KEY_F1`, `FGO_KEY_F2`: always the overlay's.
const F1: u32 = 0x3a;
const F2: u32 = 0x3b;
/// `FGO_POINTER_*`
const DOWN: u32 = 1;
const UP: u32 = 3;
const RESET: u32 = 4;

/// The game's record: its button sets, the lever, the count of touches and the touch.
const RECORD: usize = 0x150;
const SETS: std::ops::Range<usize> = 0..0x48;
const LEVER: std::ops::Range<usize> = 0x80..0x88;
const TOUCHES: std::ops::Range<usize> = 0xa8..0xa9;
const TOUCH: std::ops::Range<usize> = 0xac..0xbc;

const ACTIONS: usize = 5;
/// Changes of the controls that the log tells.
const LINES: u32 = 600;

/// `fgo_controls_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    passes: unsafe extern "C" fn() -> u32,
    presents: unsafe extern "C" fn() -> u64,
    now: unsafe extern "C" fn() -> u64,
    post_key: unsafe extern "C" fn(u32, u32) -> u32,
    pad: unsafe extern "C" fn(u64, *mut Pad) -> u32,
    drawn: unsafe extern "C" fn(u32, *const Pointer) -> u32,
    write: unsafe extern "C" fn(u64, *const u8, u32) -> u32,
    overlay: *const *mut Overlay,
    frontend: *const *mut FrontEnd,
    keys: *mut Input,
    pointer: *mut PointerInput,
}
// SAFETY (all of them): `fgo_controls_create`'s caller promises that the host's functions can be called, and that its pointers
// lead to what the header says; an overlay or a front end is there as long as its pointer is not null.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn now(&self) -> u64 {
        unsafe { (self.now)() }
    }
    fn overlay(&self) -> Option<*mut Overlay> {
        Some(unsafe { *self.overlay }).filter(|o| !o.is_null())
    }
    fn menu(&self) -> Option<*mut FrontEnd> {
        Some(unsafe { *self.frontend }).filter(|f| !f.is_null())
    }
    /// The settings menu is open over whatever is there.
    fn settings_open(&self) -> bool {
        self.overlay().is_some_and(|o| unsafe { settings::fgo_overlay_menu_open(o) != 0 })
    }
    /// The PC's menu, when it is on the screen.
    fn visible_menu(&self) -> Option<*mut FrontEnd> {
        self.menu().filter(|f| unsafe { menu::fgo_frontend_visible(*f) != 0 })
    }
    /// The same, when it also has the input.
    fn active_menu(&self) -> Option<*mut FrontEnd> {
        self.visible_menu().filter(|_| !self.settings_open())
    }
    /// The settings or the menu, drawn as windows of the game, take it.
    fn drawn_takes(&self, settings: bool, event: &Pointer) -> bool {
        unsafe { (self.drawn)(settings.into(), event) != 0 }
    }
    fn game_key(&self, kind: u32, code: u32) {
        let event = HostEvent { kind, code };
        unsafe { keys::fgo_game_input_host_sink(self.keys.cast(), from_ref(&event).cast()) }
    }
    fn game_pointer(&self, event: &Pointer) {
        unsafe { record::fgo_portable_input_pointer_sink(self.pointer.cast(), event) }
    }
    fn game_pad(&self, pad: Option<&Pad>) {
        unsafe { keys::fgo_game_input_pad(self.keys, pad.map_or(null(), from_ref)) }
    }
    /// This part of `from` into the game's record.
    fn put(&self, record: u64, from: &[u8; RECORD], part: std::ops::Range<usize>) -> bool {
        let at = record + part.start as u64;
        let mut chunks = (at..).step_by(16).zip(from[part].chunks(16));
        chunks.all(|(at, bytes)| unsafe { (self.write)(at, bytes.as_ptr(), bytes.len() as u32) != 0 })
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// Up to its NUL.
fn text(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes.split(|c| *c == 0).next().unwrap_or_default()).into_owned()
}

/// What a step of the script does.
#[derive(Clone, Copy)]
enum Act {
    Key {
        code: u32,
        down: bool,
    },
    Pad(Pad),
    /// The gamepad is the player's again.
    PadOff,
    /// A touch at x, y (0..65535).
    Tap {
        at: [u16; 2],
        down: bool,
    },
    Type(u32),
    /// Only the log is wanted.
    Note,
}
impl Act {
    fn name(&self) -> &'static str {
        match self {
            Self::Key { .. } => "key",
            Self::Pad(_) => "pad",
            Self::PadOff => "padoff",
            Self::Tap { .. } => "tap",
            Self::Type(_) => "text",
            Self::Note => "note",
        }
    }
    /// The code, whether it goes down, and the gamepad's buttons, for the log.
    fn facts(&self) -> (u32, bool, u32) {
        match *self {
            Self::Key { code, down } => (code, down, 0),
            Self::Pad(Pad { buttons, .. }) => (0, false, buttons),
            Self::Tap { at: [x, y], down } => (u32::from(x) << 16 | u32::from(y), down, 0),
            Self::Type(code) => (code, false, 0),
            Self::PadOff | Self::Note => (0, false, 0),
        }
    }
}
const BUTTONS: [(&str, u32); 14] = [
    ("a", pad::A),
    ("b", pad::B),
    ("x", pad::X),
    ("y", pad::Y),
    ("back", pad::BACK),
    ("start", pad::START),
    ("l3", 1 << 7),
    ("r3", 1 << 8),
    ("lb", pad::LEFT_SHOULDER),
    ("rb", pad::RIGHT_SHOULDER),
    ("up", pad::UP),
    ("down", pad::DOWN),
    ("left", pad::LEFT),
    ("right", pad::RIGHT),
];
/// The number at the start of a text, 0 without one.
fn number(text: &str, radix: u32) -> u64 {
    let text = text.trim_start();
    let text = if radix == 16 { text.strip_prefix("0x").or(text.strip_prefix("0X")).unwrap_or(text) } else { text };
    text.chars().map_while(|c| c.to_digit(radix)).fold(0, |n: u64, digit| n.saturating_mul(radix.into()).saturating_add(digit.into()))
}
/// `FGO_OVERLAY_SCRIPT`: "N:key:f1:tap;N:pad:a+start:lx,ly,rx,ry,lt,rt;N:padoff;N:tap:x:y;N:text:abc;N:textx:30b7,30ad;N:note",
/// where N is the image before which it happens. A tap goes up again three images later, and a text takes one for each
/// character.
fn script(text: &str) -> Vec<(u64, Act)> {
    let mut steps = Vec::new();
    for step in text.split(';') {
        let parts: Vec<&str> = step.split(':').collect();
        let [at, what, rest @ ..] = parts.as_slice() else { continue };
        let at = number(at, 10);
        match (*what, rest) {
            ("key", [name, mode @ ..]) => {
                // SAFETY: the name's own bytes.
                let code = unsafe { keys::fgo_game_key_code(name.as_ptr().cast(), name.len()) };
                let mode = mode.first().unwrap_or(&"tap");
                if code != 0 {
                    steps.push((at, Act::Key { code, down: *mode != "up" }));
                    if *mode == "tap" {
                        steps.push((at + 3, Act::Key { code, down: false }));
                    }
                }
            }
            ("pad", rest) => {
                let held = rest.first().into_iter().flat_map(|names| names.split('+'));
                let buttons = held.flat_map(|name| BUTTONS.iter().find(|b| b.0 == name)).fold(0, |all, b| all | b.1);
                let mut axes = [0.0; 6];
                for (axis, text) in axes.iter_mut().zip(rest.get(1).unwrap_or(&"").split(',')) {
                    let Ok(value) = text.trim().parse() else { break };
                    *axis = value;
                }
                let [left_x, left_y, right_x, right_y, left_trigger, right_trigger] = axes;
                steps.push((at, Act::Pad(Pad { connected: 1, buttons, left_x, left_y, right_x, right_y, left_trigger, right_trigger })));
            }
            ("padoff", _) => steps.push((at, Act::PadOff)),
            ("tap", [x, y, ..]) => {
                let place = [x, y].map(|n| number(n, 10) as u16);
                steps.extend([(at, Act::Tap { at: place, down: true }), (at + 3, Act::Tap { at: place, down: false })]);
            }
            ("text", [typed, ..]) => steps.extend((at..).zip(typed.bytes()).map(|(at, c)| (at, Act::Type(c.into())))),
            ("textx", [codes, ..]) => {
                let typed = (at..).zip(codes.split(',').map(|code| number(code, 16) as u32));
                steps.extend(typed.filter(|(_, code)| *code != 0).map(|(at, code)| (at, Act::Type(code))));
            }
            _ => steps.push((at, Act::Note)),
        }
    }
    steps.sort_by_key(|(at, _)| *at);
    steps
}

/// `fgo_controls_facts`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Facts {
    lever: u64,
    buttons: u64,
    keyboard: u64,
    gamepad: u64,
    pressed: [u64; ACTIONS],
}
/// Why the game got nothing (`FGO_CONTROLS_*`).
#[repr(u32)]
pub enum Failure {
    NoFrame = 1,
    NoButtons,
    NoLever,
    NoTouch,
}

/// `fgo_controls`
pub struct Controls {
    host: Host,
    steps: OnceCell<Vec<(u64, Act)>>,
    next: Cell<usize>,
    /// The script's gamepad, instead of the player's.
    pad: Cell<Option<Pad>>,
    /// The settings had the gamepad: what is still held then is not a press in the menu.
    settings_had_pad: Cell<bool>,
    last: Cell<Frame>,
    lines: Cell<u32>,
    facts: Cell<Facts>,
}
impl Controls {
    /// The window's pointer: whoever is on top takes it.
    fn pointer(&self, event: &Pointer) {
        let host = &self.host;
        // SAFETY (all of them): see `Host`.
        let window_of_game = host.overlay().filter(|_| host.settings_open()).is_some_and(|o| unsafe { settings::fgo_overlay_menu_external(o) != 0 });
        if window_of_game && host.drawn_takes(true, event) || host.active_menu().is_some() && host.drawn_takes(false, event) {
            return;
        }
        if let Some(front) = host.active_menu() {
            unsafe { menu::fgo_frontend_pointer(front, host.now(), event) };
        } else if !host.overlay().is_some_and(|o| unsafe { settings::fgo_overlay_pointer(o, event) != 0 }) {
            host.game_pointer(event);
        }
    }
    fn key(&self, event: &HostEvent) {
        let host = &self.host;
        let &HostEvent { kind, code } = event;
        let front = host.active_menu().filter(|_| matches!(kind, KEY_DOWN | KEY_UP | TYPED) && !matches!(code, F1 | F2));
        // SAFETY (all of them): see `Host`.
        if let Some(front) = front {
            unsafe { menu::fgo_frontend_key(front, host.now(), event) };
        } else if kind != TYPED && !host.overlay().is_some_and(|o| unsafe { settings::fgo_overlay_key(o, event) != 0 }) {
            host.game_key(kind, code);
        }
    }
    /// The settings opened: the game holds nothing any more, but it still has the window.
    fn release(&self) {
        let host = &self.host;
        // SAFETY (all of them): see `Host`.
        let focused = unsafe { (*host.keys).focused() };
        host.game_key(FOCUS_LOST, 0);
        if focused {
            host.game_key(FOCUS_GAINED, 0);
        }
        if unsafe { (*host.pointer).holds() } {
            host.game_pointer(&Pointer { kind: RESET, x: 0, y: 0 });
        }
    }
    fn steps(&self) -> &[(u64, Act)] {
        self.steps.get_or_init(|| script(&std::env::var_os("FGO_OVERLAY_SCRIPT").unwrap_or_default().to_string_lossy()))
    }
    fn run_script(&self) {
        let host = &self.host;
        // SAFETY (all of them): see `Host`.
        let present = unsafe { (host.presents)() };
        while let Some((_, act)) = self.steps().get(self.next.get()).filter(|(at, _)| *at <= present) {
            self.next.update(|next| next + 1);
            let mut status = Status::Ok as u32;
            match *act {
                Act::Key { code, down } => status = unsafe { (host.post_key)(code, down.into()) },
                Act::Pad(pad) => self.pad.set(Some(pad)),
                Act::PadOff => self.pad.set(None),
                Act::Tap { at: [x, y], down } => self.pointer(&Pointer { kind: if down { DOWN } else { UP }, x, y }),
                Act::Type(code) => self.key(&HostEvent { kind: TYPED, code }),
                Act::Note => {}
            }
            let (mut over, mut front) = ([0; 1200], [0; 700]);
            let over = host.overlay().map_or("(no overlay)".into(), |o| {
                unsafe { settings::fgo_overlay_describe(o, over.as_mut_ptr(), over.len()) };
                text(&over)
            });
            let front = host.menu().map_or(String::new(), |f| {
                unsafe { menu::fgo_frontend_describe(f, front.as_mut_ptr(), front.len()) };
                text(&front)
            });
            let (name, (code, down, buttons), pass) = (act.name(), act.facts(), host.passes());
            say!(
                host,
                "portable.overlay.script present={present} pass={pass} step={name} code=0x{code:x} down={} buttons=0x{buttons:x} status={status} | {over} | {front}",
                u32::from(down)
            );
        }
    }

    /// The gamepad as it is, or as the script says.
    fn pad(&self) -> Option<Pad> {
        let mut pad = Pad::default();
        // SAFETY: see `Host`.
        let there = unsafe { (self.host.pad)(self.host.now(), &mut pad) != 0 };
        self.pad.get().or(there.then_some(pad))
    }
    /// The gamepad goes where the player looks; what the game gets of it is the result.
    fn share_pad(&self, pad: Option<Pad>) -> Option<Pad> {
        let host = &self.host;
        let given = pad.as_ref().map_or(null(), from_ref);
        /* the menu has it: the game sees one that is at rest */
        let at_rest = pad.map(|p| Pad { connected: p.connected, ..Pad::default() });
        // SAFETY (all of them): see `Host`; the gamepads are this function's own.
        let through_overlay = |overlay, pad: Option<&Pad>| {
            let mut to_game = Pad::default();
            unsafe { settings::fgo_overlay_pad(overlay, host.now(), pad.map_or(null(), from_ref), &mut to_game) };
            to_game
        };
        let connected = |pad: &Pad| pad.connected != 0;
        match (host.overlay(), host.visible_menu()) {
            (Some(overlay), Some(front)) => {
                /* unless they are open, the settings only see the button that opens them */
                let seen =
                    pad.map(|p| if host.settings_open() { p } else { Pad { connected: p.connected, buttons: p.buttons & pad::START, ..Pad::default() } });
                through_overlay(overlay, seen.as_ref());
                if host.settings_open() {
                    self.settings_had_pad.set(true);
                } else if self.settings_had_pad.replace(false) {
                    unsafe { menu::fgo_frontend_pad_sync(front, given) };
                } else {
                    unsafe { menu::fgo_frontend_pad(front, host.now(), given) };
                }
                at_rest.filter(connected)
            }
            (Some(overlay), None) => {
                /* a hidden menu keeps its reference */
                if let Some(front) = host.menu() {
                    unsafe { menu::fgo_frontend_pad(front, host.now(), given) };
                }
                Some(through_overlay(overlay, pad.as_ref())).filter(connected)
            }
            (None, Some(front)) => {
                unsafe { menu::fgo_frontend_pad(front, host.now(), given) };
                at_rest.filter(connected)
            }
            (None, None) => pad,
        }
    }
    /// The player's controls, as the game's record has them.
    fn play(&self, record: u64) -> Result<(), Failure> {
        let host = &self.host;
        host.game_pad(self.share_pad(self.pad()).as_ref());
        let (mut frame, mut bytes) = (Frame::default(), [0; RECORD]);
        let pass = u64::from(host.passes());
        // SAFETY (all of them): see `Host`; the rest is this function's own.
        let made = unsafe { keys::fgo_game_input_step(host.keys, pass, &mut frame) } == Status::Ok
            && unsafe { record::fgo_portable_input_gameplay(&frame, bytes.as_mut_ptr().cast(), RECORD as u32) } == Status::Ok;
        if !made {
            return Err(Failure::NoFrame);
        }
        if !host.put(record, &bytes, SETS) {
            return Err(Failure::NoButtons);
        }
        if !host.put(record, &bytes, LEVER) {
            return Err(Failure::NoLever);
        }
        let moves = |f: &Frame| f.move_x != 0.0 || f.move_y != 0.0;
        let Frame { move_x, move_y, held, pressed, released, keyboard_active, pad_active } = frame;
        if (pressed != 0 || released != 0 || moves(&frame) != moves(&self.last.get())) && self.lines.get() < LINES {
            self.lines.update(|lines| lines + 1);
            let focus = u32::from(unsafe { (*host.keys).focused() });
            say!(
                host,
                "portable.game_input pass={pass} move=({move_x:.3},{move_y:.3}) held=0x{held:x} pressed=0x{pressed:x} released=0x{released:x} keyboard={keyboard_active} gamepad={pad_active} focus={focus}"
            );
        }
        self.last.set(frame);
        self.facts.update(|mut facts| {
            facts.lever += u64::from(moves(&frame));
            facts.buttons += u64::from(held != 0);
            facts.keyboard += u64::from(keyboard_active != 0);
            facts.gamepad += u64::from(pad_active != 0);
            for (i, count) in facts.pressed.iter_mut().enumerate() {
                *count += u64::from(pressed >> i & 1);
            }
            facts
        });
        Ok(())
    }
    /// The player's finger, which is the mouse: only the places that are known to be the touch's are written.
    fn touch(&self, record: u64) -> Result<(), Failure> {
        let host = &self.host;
        let mut bytes = [0; RECORD];
        // SAFETY (both): see `Host`; the bytes are this function's own.
        if unsafe { record::fgo_portable_input_frame(host.pointer, host.passes().into()) } != Status::Ok {
            return Err(Failure::NoFrame);
        }
        let known = unsafe { record::fgo_portable_input_raw(host.pointer, bytes.as_mut_ptr().cast(), RECORD as u32) } == Status::Ok;
        let written = known && host.put(record, &bytes, TOUCHES) && host.put(record, &bytes, TOUCH);
        written.then_some(()).ok_or(Failure::NoTouch)
    }
}

pub(crate) mod ffi {
    use super::*;

    /// # Safety
    /// The host's functions and pointers are what `guest_controls.h` says, until `fgo_controls_destroy`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_create(host: *const Host) -> *mut Controls {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        let controls = Controls {
            host,
            steps: OnceCell::new(),
            next: Cell::new(0),
            pad: Cell::new(None),
            settings_had_pad: Cell::new(false),
            last: Cell::default(),
            lines: Cell::new(0),
            facts: Cell::default(),
        };
        controls.steps();
        Box::into_raw(Box::new(controls))
    }
    /// # Safety
    /// `controls` is from `fgo_controls_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_destroy(controls: *mut Controls) {
        if !controls.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(controls) });
        }
    }
    /// # Safety
    /// `controls` is from `fgo_controls_create`, used by one thread; so for all that follow. The event can be read.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_pointer(controls: *mut c_void, event: *const Pointer) {
        // SAFETY: the caller's.
        unsafe { (*controls.cast::<Controls>()).pointer(&*event) }
    }
    /// # Safety
    /// See `fgo_controls_pointer`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_key(controls: *mut c_void, event: *const HostEvent) {
        // SAFETY: the caller's.
        unsafe { (*controls.cast::<Controls>()).key(&*event) }
    }
    /// # Safety
    /// See `fgo_controls_pointer`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_release(controls: *const Controls) {
        // SAFETY: the caller's.
        unsafe { (*controls).release() }
    }
    /// # Safety
    /// See `fgo_controls_pointer`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_steps(controls: *const Controls) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*controls).steps().len() as u32 }
    }
    /// # Safety
    /// See `fgo_controls_pointer`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_script(controls: *const Controls) {
        // SAFETY: the caller's.
        unsafe { (*controls).run_script() }
    }
    /// # Safety
    /// See `fgo_controls_pointer`; the host can write at `record`, or says that it cannot.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_touch(controls: *const Controls, record: u64) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*controls).touch(record) }.map_or_else(|why| why as u32, |()| 0)
    }
    /// # Safety
    /// See `fgo_controls_touch`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_play(controls: *const Controls, record: u64) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*controls).play(record) }.map_or_else(|why| why as u32, |()| 0)
    }
    /// # Safety
    /// See `fgo_controls_pointer`; `out` can be written.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_controls_get(controls: *const Controls, out: *mut Facts) {
        // SAFETY: the caller's.
        unsafe { out.write((*controls).facts.get()) }
    }
}
