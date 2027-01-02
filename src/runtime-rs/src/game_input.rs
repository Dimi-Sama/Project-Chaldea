//! Keys, mouse buttons and a standard gamepad to the game's own logical controls (contract: `src/runtime/game_input.h`).
//! Nothing here knows the game image or a cabinet board; the projection onto the game's record is `portable_input`.
use crate::Status;

pub const ACTIONS: usize = 5;
pub const MOVES: usize = 4;
pub const KEYS: usize = 3;
const KEY_LIMIT: u32 = 0x110;
const LEFT_TRIGGER: u32 = 1 << 15;
const RIGHT_TRIGGER: u32 = 1 << 16;
const BUTTON_MASK: u32 = (1 << 17) - 1;

/// `FGO_KEY_*`: the names of the configuration text and the physical keys (USB HID usages; the mouse above them).
#[rustfmt::skip]
const KEY_NAMES: [(&str, u16); 101] = [
    ("a", 0x04), ("b", 0x05), ("c", 0x06), ("d", 0x07), ("e", 0x08), ("f", 0x09), ("g", 0x0a), ("h", 0x0b), ("i", 0x0c),
    ("j", 0x0d), ("k", 0x0e), ("l", 0x0f), ("m", 0x10), ("n", 0x11), ("o", 0x12), ("p", 0x13), ("q", 0x14), ("r", 0x15),
    ("s", 0x16), ("t", 0x17), ("u", 0x18), ("v", 0x19), ("w", 0x1a), ("x", 0x1b), ("y", 0x1c), ("z", 0x1d),
    ("1", 0x1e), ("2", 0x1f), ("3", 0x20), ("4", 0x21), ("5", 0x22), ("6", 0x23), ("7", 0x24), ("8", 0x25), ("9", 0x26), ("0", 0x27),
    ("enter", 0x28), ("escape", 0x29), ("backspace", 0x2a), ("tab", 0x2b), ("space", 0x2c), ("minus", 0x2d), ("equals", 0x2e),
    ("left_bracket", 0x2f), ("right_bracket", 0x30), ("backslash", 0x31), ("semicolon", 0x33), ("apostrophe", 0x34),
    ("grave", 0x35), ("comma", 0x36), ("period", 0x37), ("slash", 0x38), ("caps_lock", 0x39),
    ("f1", 0x3a), ("f2", 0x3b), ("f3", 0x3c), ("f4", 0x3d), ("f5", 0x3e), ("f6", 0x3f), ("f7", 0x40), ("f8", 0x41),
    ("f9", 0x42), ("f10", 0x43), ("f11", 0x44), ("f12", 0x45),
    ("insert", 0x49), ("home", 0x4a), ("page_up", 0x4b), ("delete", 0x4c), ("end", 0x4d), ("page_down", 0x4e),
    ("right", 0x4f), ("left", 0x50), ("down", 0x51), ("up", 0x52),
    ("kp_divide", 0x54), ("kp_multiply", 0x55), ("kp_minus", 0x56), ("kp_plus", 0x57), ("kp_enter", 0x58), ("kp_1", 0x59),
    ("kp_2", 0x5a), ("kp_3", 0x5b), ("kp_4", 0x5c), ("kp_5", 0x5d), ("kp_6", 0x5e), ("kp_7", 0x5f), ("kp_8", 0x60),
    ("kp_9", 0x61), ("kp_0", 0x62), ("kp_period", 0x63),
    ("left_ctrl", 0xe0), ("left_shift", 0xe1), ("left_alt", 0xe2), ("right_ctrl", 0xe4), ("right_shift", 0xe5), ("right_alt", 0xe6),
    ("mouse_right", 0x101), ("mouse_middle", 0x102), ("mouse_x1", 0x103), ("mouse_x2", 0x104),
];
/// `FGO_PAD_*` as bit numbers: by the usual names, by position, and by what a PlayStation pad prints on them.
#[rustfmt::skip]
const PAD_NAMES: [(&str, u32); 31] = [
    ("a", 0), ("b", 1), ("x", 2), ("y", 3), ("back", 4), ("guide", 5), ("start", 6), ("left_stick", 7), ("right_stick", 8),
    ("left_shoulder", 9), ("right_shoulder", 10), ("dpad_up", 11), ("dpad_down", 12), ("dpad_left", 13), ("dpad_right", 14),
    ("left_trigger", 15), ("right_trigger", 16),
    ("south", 0), ("east", 1), ("west", 2), ("north", 3), ("cross", 0), ("circle", 1), ("square", 2), ("triangle", 3),
    ("l1", 9), ("r1", 10), ("l2", 15), ("r2", 16), ("l3", 7), ("r3", 8),
];
const ACTION_NAMES: [&str; ACTIONS] = ["attack", "dash", "target", "noble_phantasm", "camera"];
const MOVE_NAMES: [&str; MOVES] = ["move.up", "move.down", "move.left", "move.right"];

/// None for a key without a name.
#[cfg_attr(not(feature = "engine"), allow(dead_code))]
pub fn key_name(code: u32) -> Option<&'static str> {
    KEY_NAMES.iter().find(|(_, c)| u32::from(*c) == code).map(|&(name, _)| name)
}
fn key_code(name: &[u8]) -> Option<u16> {
    KEY_NAMES.iter().find(|(n, _)| n.as_bytes() == name).map(|&(_, code)| code)
}

/// `fgo_gamepad_state`: axes -1..1 with +y up, triggers 0..1.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Pad {
    pub connected: u32,
    pub buttons: u32,
    pub left_x: f32,
    pub left_y: f32,
    pub right_x: f32,
    pub right_y: f32,
    pub left_trigger: f32,
    pub right_trigger: f32,
}

/// `FGO_PAD_*`.
pub mod pad {
    pub const A: u32 = 1;
    pub const B: u32 = 1 << 1;
    pub const X: u32 = 1 << 2;
    pub const Y: u32 = 1 << 3;
    pub const BACK: u32 = 1 << 4;
    pub const START: u32 = 1 << 6;
    pub const LEFT_SHOULDER: u32 = 1 << 9;
    pub const RIGHT_SHOULDER: u32 = 1 << 10;
    pub const UP: u32 = 1 << 11;
    pub const DOWN: u32 = 1 << 12;
    pub const LEFT: u32 = 1 << 13;
    pub const RIGHT: u32 = 1 << 14;
    pub const LEFT_TRIGGER: u32 = 1 << 15;
    pub const RIGHT_TRIGGER: u32 = 1 << 16;
}
/// `FGO_KEY_*` the menus use.
pub mod key {
    pub const A: u32 = 0x04;
    pub const D: u32 = 0x07;
    pub const S: u32 = 0x16;
    pub const W: u32 = 0x1a;
    pub const ENTER: u32 = 0x28;
    pub const ESCAPE: u32 = 0x29;
    pub const BACKSPACE: u32 = 0x2a;
    pub const TAB: u32 = 0x2b;
    pub const SPACE: u32 = 0x2c;
    pub const F1: u32 = 0x3a;
    pub const F2: u32 = 0x3b;
    pub const F3: u32 = 0x3c;
    pub const C: u32 = 0x06;
    pub const N: u32 = 0x11;
    pub const HOME: u32 = 0x4a;
    pub const PAGE_UP: u32 = 0x4b;
    pub const DELETE: u32 = 0x4c;
    pub const END: u32 = 0x4d;
    pub const PAGE_DOWN: u32 = 0x4e;
    pub const RIGHT: u32 = 0x4f;
    pub const LEFT: u32 = 0x50;
    pub const DOWN: u32 = 0x51;
    pub const UP: u32 = 0x52;
    pub const KP_ENTER: u32 = 0x58;
}
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Direction {
    Up,
    Down,
    Left,
    Right,
}
impl Pad {
    /// Where the d-pad or the left stick points in a menu.
    pub fn direction(&self) -> Option<Direction> {
        let held = |button| self.buttons & button != 0;
        match () {
            () if held(pad::UP) || self.left_y > 0.6 => Some(Direction::Up),
            () if held(pad::DOWN) || self.left_y < -0.6 => Some(Direction::Down),
            () if held(pad::LEFT) || self.left_x < -0.6 => Some(Direction::Left),
            () if held(pad::RIGHT) || self.left_x > 0.6 => Some(Direction::Right),
            () => None,
        }
    }
}
/// A held direction repeats: at once, after a pause, then every `every` nanoseconds.
#[derive(Default)]
pub struct Repeat {
    held: Option<Direction>,
    next: u64,
}
impl Repeat {
    const PAUSE: u64 = 380_000_000;
    pub fn step(&mut self, now: u64, direction: Option<Direction>, every: u64) -> Option<Direction> {
        let fresh = direction != self.held;
        if !fresh && (direction.is_none() || now < self.next) {
            return None;
        }
        *self = Self { held: direction, next: now.wrapping_add(if fresh { Self::PAUSE } else { every }) };
        direction
    }
    /// A direction that is held already waits for its release.
    pub fn ignore(&mut self, direction: Option<Direction>) {
        *self = Self { held: direction, next: u64::MAX };
    }
}

/// `fgo_game_bindings`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Bindings {
    pub move_keys: [[u16; KEYS]; MOVES],
    pub action_keys: [[u16; KEYS]; ACTIONS],
    zero: u16,
    pub action_pad: [u32; ACTIONS],
    pad_enabled: u32,
    keyboard_enabled: u32,
    pub pad_move_stick: u32,
    pub pad_dpad_moves: u32,
    pad_background: u32,
    pad_deadzone: f32,
    pad_outer: f32,
    trigger_threshold: f32,
}
impl Default for Bindings {
    fn default() -> Self {
        let keys = |names: &[&str]| {
            let mut out = [0; KEYS];
            for (to, name) in out.iter_mut().zip(names) {
                *to = key_code(name.as_bytes()).expect("a name of the table");
            }
            out
        };
        Self {
            move_keys: [keys(&["w", "up"]), keys(&["s", "down"]), keys(&["a", "left"]), keys(&["d", "right"])],
            action_keys: [keys(&["mouse_right", "e"]), keys(&["left_shift"]), keys(&["q", "f"]), keys(&["space"]), keys(&["c", "mouse_middle"])],
            zero: 0,
            /* X or right trigger; A or right shoulder; B or left shoulder; Y; right stick */
            action_pad: [1 << 2 | RIGHT_TRIGGER, 1 | 1 << 10, 1 << 1 | 1 << 9, 1 << 3, 1 << 8],
            pad_enabled: 1,
            keyboard_enabled: 1,
            pad_move_stick: 0,
            pad_dpad_moves: 1,
            pad_background: 0,
            pad_deadzone: 0.24,
            pad_outer: 0.95,
            trigger_threshold: 0.25,
        }
    }
}
impl Bindings {
    fn valid(&self) -> bool {
        [self.pad_enabled, self.keyboard_enabled, self.pad_move_stick, self.pad_dpad_moves, self.pad_background].iter().all(|&f| f <= 1)
            && (0.0..=0.9).contains(&self.pad_deadzone)
            && self.pad_outer >= self.pad_deadzone + 0.05
            && self.pad_outer <= 1.0
            && (0.05..=0.95).contains(&self.trigger_threshold)
            && self.move_keys.iter().chain(&self.action_keys).flatten().all(|&k| u32::from(k) < KEY_LIMIT)
            && self.action_pad.iter().all(|b| b & !BUTTON_MASK == 0)
    }
    /// The settings of `text` over these; on error the line and the reason.
    pub(crate) fn parse(&self, text: &[u8]) -> Result<Self, (usize, &'static str)> {
        let mut next = *self;
        let mut last = 0;
        let lines = text.split_inclusive(|&c| c == b'\n').map(|l| l.strip_suffix(b"\n").unwrap_or(l));
        for (line, content) in lines.enumerate().map(|(i, l)| (i + 1, l)) {
            last = line;
            let content = trim(content.split(|&c| c == b'#').next().unwrap_or_default());
            if content.is_empty() {
                continue;
            }
            let equals = content.iter().position(|&c| c == b'=').ok_or((line, "expected name = value"))?;
            let known = next.set(trim(&content[..equals]), trim(&content[equals + 1..])).ok_or((line, "unknown setting"))?;
            known.ok_or((line, "invalid value"))?;
        }
        if next.valid() { Ok(next) } else { Err((last, "settings out of range (deadzone 0..0.9, outer deadzone+0.05..1, trigger 0.05..0.95)")) }
    }
    /// None: no such setting. Some(None): the value is not one it can have.
    fn set(&mut self, name: &[u8], value: &[u8]) -> Option<Option<()>> {
        fn put<T>(to: &mut T, value: Option<T>) -> Option<Option<()>> {
            Some(value.map(|v| *to = v))
        }
        if let Some(i) = MOVE_NAMES.iter().position(|n| n.as_bytes() == name) {
            return put(&mut self.move_keys[i], keys(value));
        }
        let action = |name: &[u8]| ACTION_NAMES.iter().position(|n| n.as_bytes() == name);
        if let Some(i) = action(name) {
            return put(&mut self.action_keys[i], keys(value));
        }
        if let Some(i) = name.strip_prefix(b"pad.").and_then(action) {
            return put(&mut self.action_pad[i], buttons(value));
        }
        let flag = match value {
            b"0" => Some(0),
            b"1" => Some(1),
            _ => None,
        };
        match name {
            b"pad.move" => put(
                &mut self.pad_move_stick,
                match value {
                    b"left_stick" => Some(0),
                    b"right_stick" => Some(1),
                    _ => None,
                },
            ),
            b"pad.dpad_moves" => put(&mut self.pad_dpad_moves, flag),
            b"pad.enabled" => put(&mut self.pad_enabled, flag),
            b"pad.background" => put(&mut self.pad_background, flag),
            b"keyboard.enabled" => put(&mut self.keyboard_enabled, flag),
            b"pad.deadzone" => put(&mut self.pad_deadzone, fraction(value)),
            b"pad.outer" => put(&mut self.pad_outer, fraction(value)),
            b"pad.trigger_threshold" => put(&mut self.trigger_threshold, fraction(value)),
            _ => None,
        }
    }
}
fn is_space(c: u8) -> bool {
    matches!(c, b' ' | b'\t' | b'\r')
}
fn trim(mut t: &[u8]) -> &[u8] {
    while let [first, rest @ ..] = t
        && is_space(*first)
    {
        t = rest;
    }
    while let [rest @ .., last] = t
        && is_space(*last)
    {
        t = rest;
    }
    t
}
/// The words of "a, b c": at least one and at most `max`; "none" alone is no word.
fn words(value: &[u8], max: usize) -> Option<Vec<&[u8]>> {
    let words: Vec<_> = value.split(|&c| is_space(c) || c == b',').filter(|w| !w.is_empty()).collect();
    match words[..] {
        [b"none"] => Some(Vec::new()),
        _ => (1..=max).contains(&words.len()).then_some(words),
    }
}
fn keys(value: &[u8]) -> Option<[u16; KEYS]> {
    let mut out = [0; KEYS];
    for (to, word) in out.iter_mut().zip(words(value, KEYS)?) {
        *to = key_code(word)?;
    }
    Some(out)
}
fn buttons(value: &[u8]) -> Option<u32> {
    words(value, 8)?.into_iter().try_fold(0, |mask, word| Some(mask | 1 << PAD_NAMES.iter().find(|(n, _)| n.as_bytes() == word)?.1))
}
/// A plain decimal number from 0 to 1.
fn fraction(value: &[u8]) -> Option<f32> {
    let plain = (1..32).contains(&value.len()) && value.iter().all(|c| c.is_ascii_digit() || *c == b'.');
    let number: f64 = plain.then(|| str::from_utf8(value).ok()?.parse().ok()).flatten()?;
    (0.0..=1.0).contains(&number).then_some(number as f32)
}

/// `fgo_game_input_frame`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Frame {
    pub move_x: f32,
    pub move_y: f32,
    pub held: u32,
    pub pressed: u32,
    pub released: u32,
    pub keyboard_active: u32,
    pub pad_active: u32,
}
#[derive(Clone, Copy)]
#[repr(transparent)]
struct KeySet([u8; (KEY_LIMIT / 8) as usize]);
impl KeySet {
    const EMPTY: Self = Self([0; (KEY_LIMIT / 8) as usize]);
    fn has(&self, code: u32) -> bool {
        code != 0 && code < KEY_LIMIT && self.0[code as usize >> 3] >> (code & 7) & 1 != 0
    }
    fn set(&mut self, code: u32, down: bool) {
        let bit = 1 << (code & 7);
        let byte = &mut self.0[code as usize >> 3];
        *byte = if down { *byte | bit } else { *byte & !bit };
    }
}
/// `fgo_game_input`: owned by the caller, who reads its counters.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Input {
    bindings: Bindings,
    down: KeySet,
    /// Pressed since the last frame: a short tap survives a long frame.
    latched: KeySet,
    pad: Pad,
    focused: u32,
    initialized: u32,
    previous_held: u32,
    frame_ready: u32,
    last_frame: u64,
    last: Frame,
    zero: u32,
    key_events: u64,
    ignored_repeats: u64,
    focus_losses: u64,
    pad_connects: u64,
    pad_disconnects: u64,
    frames: u64,
}
fn within_unit(x: f32, y: f32) -> (f32, f32) {
    let length = (x * x + y * y).sqrt();
    if length > 1.0 { (x / length, y / length) } else { (x, y) }
}
fn difference(plus: bool, minus: bool) -> f32 {
    f32::from(i8::from(plus) - i8::from(minus))
}
impl Input {
    /// The window has the keyboard.
    pub fn focused(&self) -> bool {
        self.focused != 0
    }
    fn new(bindings: Bindings) -> Option<Self> {
        bindings.valid().then_some(Self {
            bindings,
            down: KeySet::EMPTY,
            latched: KeySet::EMPTY,
            pad: Pad::default(),
            focused: 0,
            initialized: 1,
            previous_held: 0,
            frame_ready: 0,
            last_frame: 0,
            last: Frame::default(),
            zero: 0,
            key_events: 0,
            ignored_repeats: 0,
            focus_losses: 0,
            pad_connects: 0,
            pad_disconnects: 0,
            frames: 0,
        })
    }
    fn event(&mut self, kind: u32, code: u32) {
        const DOWN: u32 = 1;
        const UP: u32 = 2;
        const FOCUS_LOST: u32 = 3;
        const FOCUS_GAINED: u32 = 4;
        let key = code != 0 && code < KEY_LIMIT;
        match kind {
            DOWN if key && self.down.has(code) => self.ignored_repeats += 1,
            DOWN if key => {
                self.down.set(code, true);
                self.latched.set(code, true);
                self.key_events += 1;
            }
            UP if key && self.down.has(code) => {
                self.down.set(code, false);
                self.key_events += 1;
            }
            FOCUS_LOST => {
                /* nothing stays held behind an unfocused window, not even a press no frame has seen */
                (self.down, self.latched) = (KeySet::EMPTY, KeySet::EMPTY);
                self.focus_losses += u64::from(self.focused != 0);
                self.focused = 0;
            }
            FOCUS_GAINED => self.focused = 1,
            _ => {}
        }
    }
    fn pad(&mut self, pad: Option<&Pad>) {
        /* a backend may hand over anything: what is not a number is centred */
        let axis = |v: f32, low: f32| if v.is_nan() || v.abs() > 1e30 { 0.0 } else { v.clamp(low, 1.0) };
        let next = pad.filter(|p| p.connected != 0).map_or_else(Pad::default, |p| Pad {
            connected: 1,
            buttons: p.buttons & BUTTON_MASK & !(LEFT_TRIGGER | RIGHT_TRIGGER),
            left_x: axis(p.left_x, -1.0),
            left_y: axis(p.left_y, -1.0),
            right_x: axis(p.right_x, -1.0),
            right_y: axis(p.right_y, -1.0),
            left_trigger: axis(p.left_trigger, 0.0),
            right_trigger: axis(p.right_trigger, 0.0),
        });
        self.pad_connects += u64::from(next.connected > self.pad.connected);
        self.pad_disconnects += u64::from(next.connected < self.pad.connected);
        self.pad = next;
    }
    /// Movement and actions of the keyboard and mouse.
    fn keyboard(&self) -> (f32, f32, u32) {
        let b = &self.bindings;
        if b.keyboard_enabled == 0 {
            return (0.0, 0.0, 0);
        }
        let any = |keys: &[u16; KEYS]| keys.iter().any(|&k| self.down.has(k.into()) || self.latched.has(k.into()));
        let [up, down, left, right] = b.move_keys.each_ref().map(any);
        let (x, y) = within_unit(difference(right, left), difference(up, down));
        (x, y, b.action_keys.iter().enumerate().fold(0, |held, (i, keys)| held | u32::from(any(keys)) << i))
    }
    fn gamepad(&self) -> (f32, f32, u32) {
        let (b, pad) = (&self.bindings, &self.pad);
        if b.pad_enabled == 0 || pad.connected == 0 || (self.focused == 0 && b.pad_background == 0) {
            return (0.0, 0.0, 0);
        }
        let mut buttons = pad.buttons;
        if pad.left_trigger >= b.trigger_threshold {
            buttons |= LEFT_TRIGGER;
        }
        if pad.right_trigger >= b.trigger_threshold {
            buttons |= RIGHT_TRIGGER;
        }
        let held = b.action_pad.iter().enumerate().fold(0, |held, (i, mask)| held | u32::from(buttons & mask != 0) << i);
        let (x, y) = if b.pad_move_stick != 0 { (pad.right_x, pad.right_y) } else { (pad.left_x, pad.left_y) };
        let length = (x * x + y * y).sqrt();
        let mut best = (0.0, 0.0);
        if length > b.pad_deadzone {
            /* a round dead zone, movement starts from zero at its edge */
            let scaled = ((length - b.pad_deadzone) / (b.pad_outer - b.pad_deadzone)).min(1.0);
            best = (x / length * scaled, y / length * scaled);
        }
        if b.pad_dpad_moves != 0 {
            let on = |bit: u32| buttons >> bit & 1 != 0;
            let (dx, dy) = within_unit(difference(on(14), on(13)), difference(on(11), on(12)));
            if dx * dx + dy * dy > best.0 * best.0 + best.1 * best.1 {
                best = (dx, dy);
            }
        }
        (best.0, best.1, held)
    }
    fn step(&mut self, frame: u64) -> Result<Frame, Status> {
        if self.frame_ready != 0 && frame <= self.last_frame {
            return if frame == self.last_frame { Ok(self.last) } else { Err(Status::Invalid) };
        }
        let (kx, ky, k_held) = self.keyboard();
        let (px, py, p_held) = self.gamepad();
        /* two devices never add up: the larger movement wins */
        let (move_x, move_y) = if kx * kx + ky * ky >= px * px + py * py { (kx, ky) } else { (px, py) };
        let held = k_held | p_held;
        let active = |x: f32, y: f32, held: u32| u32::from(held != 0 || x != 0.0 || y != 0.0);
        self.last = Frame {
            move_x,
            move_y,
            held,
            pressed: held & !self.previous_held,
            released: self.previous_held & !held,
            keyboard_active: active(kx, ky, k_held),
            pad_active: active(px, py, p_held),
        };
        self.previous_held = held;
        self.latched = KeySet::EMPTY;
        self.last_frame = frame;
        self.frame_ready = 1;
        self.frames += 1;
        Ok(self.last)
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::{
        ffi::{c_char, c_void},
        slice,
        sync::LazyLock,
    };

    /// The names with a NUL, for `fgo_game_key_name`.
    static C_NAMES: LazyLock<Vec<(Vec<u8>, u16)>> = LazyLock::new(|| KEY_NAMES.iter().map(|&(n, code)| ([n.as_bytes(), b"\0"].concat(), code)).collect());

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_game_key_name(code: u32) -> *const c_char {
        C_NAMES.iter().find(|(_, c)| u32::from(*c) == code).map_or(std::ptr::null(), |(n, _)| n.as_ptr().cast())
    }
    /// # Safety
    /// Every function here: pointers are null or valid for what the header says.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_key_code(name: *const c_char, length: usize) -> u32 {
        if name.is_null() {
            return 0;
        }
        // SAFETY: the caller's promise.
        key_code(unsafe { slice::from_raw_parts(name.cast(), length) }).map_or(0, u32::from)
    }
    /// # Safety
    /// See `fgo_game_key_code`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_bindings_default(out: *mut Bindings) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            unsafe { out.write(Bindings::default()) };
        }
    }
    /// # Safety
    /// See `fgo_game_key_code`; `error` is null or holds `error_bytes`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_bindings_parse(bindings: *mut Bindings, text: *const u8, bytes: usize, error: *mut c_char, error_bytes: usize) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let error: &mut [u8] = if error.is_null() { &mut [] } else { slice::from_raw_parts_mut(error.cast(), error_bytes) };
            if let Some(first) = error.first_mut() {
                *first = 0;
            }
            let Some(bindings) = bindings.as_mut().filter(|b| (!text.is_null() || bytes == 0) && b.valid()) else { return Status::Invalid };
            let text = if bytes == 0 { &[] } else { slice::from_raw_parts(text, bytes) };
            match bindings.parse(text) {
                Ok(next) => {
                    *bindings = next;
                    Status::Ok
                }
                Err((line, reason)) => {
                    crate::blob::put_text(error, format!("line {line}: {reason}").as_bytes());
                    Status::Invalid
                }
            }
        }
    }
    /// # Safety
    /// See `fgo_game_key_code`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_input_init(s: *mut Input, bindings: *const Bindings) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match Input::new(bindings.as_ref().copied().unwrap_or_default()).filter(|_| !s.is_null()) {
                Some(new) => {
                    s.write(new);
                    Status::Ok
                }
                None => Status::Invalid,
            }
        }
    }
    unsafe fn ready<'a>(s: *mut Input) -> Option<&'a mut Input> {
        // SAFETY: the promise of the functions below.
        unsafe { s.as_mut() }.filter(|s| s.initialized == 1)
    }
    /// `fgo_host_input_event`.
    #[repr(C)]
    pub struct Event {
        kind: u32,
        code: u32,
    }
    /// # Safety
    /// See `fgo_game_key_code`; `user` is a `fgo_game_input`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_input_host_sink(user: *mut c_void, event: *const Event) {
        // SAFETY: the caller's promise.
        if let (Some(s), Some(e)) = unsafe { (ready(user.cast()), event.as_ref()) } {
            s.event(e.kind, e.code);
        }
    }
    /// # Safety
    /// See `fgo_game_key_code`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_input_pad(s: *mut Input, pad: *const Pad) {
        // SAFETY: the caller's promise.
        if let (Some(s), pad) = unsafe { (ready(s), pad.as_ref()) } {
            s.pad(pad);
        }
    }
    /// # Safety
    /// See `fgo_game_key_code`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_game_input_step(s: *mut Input, frame: u64, out: *mut Frame) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(s), false) = (ready(s), out.is_null()) else { return Status::Invalid };
            s.step(frame).map(|f| out.write(f)).into()
        }
    }
}
