//! A new Master from the PC's own creation screen, and the way back to the PC's menu (contract:
//! `src/guest/boot/executor/guest_creation.h`; how the game's side was understood is in `guest_creation.inc`).
//!
//! The game's own registration runs and makes the Master. Only what it would ask the player is answered with what they chose on
//! the PC's screen, and its question whether to save is pressed for them.
//!
//! No borrow of the state is held over a call into the game or the host.
use super::eh::machine::{Cpu, Machine, Memory, RAX, RCX, RDX};
use crate::master_create::NAME_BYTES;
use std::{
    cell::{Cell, RefCell},
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
};

/// `fgo_creation_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    call: unsafe extern "C" fn(*mut Cpu, u64, *const u64, u32) -> u64,
    log: unsafe extern "C" fn(*const c_char),
    pass: unsafe extern "C" fn() -> u32,
    read: unsafe extern "C" fn(u64, *mut f32, u32) -> u32,
    mode: unsafe extern "C" fn(*mut [u32; 2]) -> u32,
    pointer: unsafe extern "C" fn(u32, u16, u16),
    phase: unsafe extern "C" fn() -> u32,
    ready: unsafe extern "C" fn(),
    checked: unsafe extern "C" fn(u32),
    entry: *const u64,
}

/* FGO_POINTER_* */
const DOWN: u32 = 1;
const MOVE: u32 = 2;
const UP: u32 = 3;
/* FGO_FRONTEND_* */
const STARTING: u32 = 1;
const IN_GAME: u32 = 2;

const fn image(at: u64) -> u64 {
    0x1_4000_0000 + at
}
/// The state of the game's reading of a card.
const CARD_READ: u64 = image(0x1c5_85e0 + 0x80);
/// Its window with the questions around a card.
const CARD_WINDOW: u64 = image(0x1c5_7ab0);
/// Its End Game button, and the windows that would lie over it.
const GIVE_UP: u64 = image(0x1c5_41c0);
const WINDOWS: u64 = image(0x1c3_cd60);

/// At most as long as a name can be, with its 0.
fn name(text: &CStr) -> CString {
    let bytes = text.to_bytes();
    CString::new(&bytes[..bytes.len().min(NAME_BYTES - 1)]).unwrap_or_default()
}

/// A press of the player's pointer that takes a few passes.
#[derive(Clone, Copy, Default)]
struct Press {
    /// 0: none. 1: about to go down.
    step: u32,
    x: u16,
    y: u16,
}
impl Press {
    /// In the middle of this rectangle of the game's screen: left, top, right, bottom.
    fn on([left, top, right, bottom]: [f32; 4]) -> Self {
        let of = |a: f32, b: f32, last: f32| ((a + b) * 0.5 * 65535.0 / last) as u16;
        Self { step: 1, x: of(left, right, 1919.0), y: of(top, bottom, 1079.0) }
    }
}
fn on_screen([left, top, right, bottom]: [f32; 4]) -> bool {
    left >= 0.0 && top >= 0.0 && right <= 1919.0 && bottom <= 1079.0 && left < right && top < bottom
}

/// How often the game asked, for the log.
#[derive(Clone, Copy, Default)]
struct Counts {
    terms_skipped: u32,
    terms_answered: u32,
    gender_skipped: u32,
    gender_answered: u32,
    name_skipped: u32,
    name_answered: u32,
    yes_presses: u32,
}
#[derive(Default)]
struct Registration {
    active: Cell<bool>,
    name: RefCell<CString>,
    look: Cell<u32>,
    counts: Cell<Counts>,
    press: Cell<Press>,
    pressed_at: Cell<u32>,
}

/// `fgo_creation`
pub struct Creation {
    host: Host,
    registration: Registration,
    /// The name that the game is to check in the next pass.
    to_check: Cell<Option<CString>>,
    leaving: Cell<Press>,
    noted: Cell<u32>,
}
macro_rules! say {
    ($to:expr, $($text:tt)*) => { $to.log(format_args!($($text)*)) };
}
const LOOKS: [&str; 2] = ["male", "female"];

impl Creation {
    fn log(&self, text: Arguments) {
        let text = CString::new(text.to_string()).unwrap_or_default();
        // SAFETY: the promise of `fgo_creation_create`, here and below.
        unsafe { (self.host.log)(text.as_ptr()) }
    }
    fn pass(&self) -> u32 {
        // SAFETY: see `log`.
        unsafe { (self.host.pass)() }
    }
    fn phase(&self) -> u32 {
        // SAFETY: see `log`.
        unsafe { (self.host.phase)() }
    }
    fn point(&self, kind: u32, at: Press) {
        // SAFETY: see `log`.
        unsafe { (self.host.pointer)(kind, at.x, at.y) }
    }
    /// The state of the game's registration, once it was seen.
    fn entry_state(&self, memory: Memory) -> Option<u32> {
        // SAFETY: see `log`.
        let entry = unsafe { *self.host.entry };
        (entry != 0).then(|| memory.get(entry + 0x80))
    }
    /// Calls a function of the game.
    fn call(&self, m: Machine, function: u64, arguments: &[u64]) -> u64 {
        // SAFETY: see `log`; the host reads `arguments` before the call.
        unsafe { (self.host.call)(m.cpu(), function, arguments.as_ptr(), arguments.len() as u32) }
    }
    /// The rectangle of a button.
    fn rectangle(&self, button: u64) -> Option<[f32; 4]> {
        let mut r = [0.0; 4];
        // SAFETY: see `log`; there is room for two numbers at both places.
        let read = unsafe { (self.host.read)(button + 0x10, r.as_mut_ptr(), 8) == 0 && (self.host.read)(button + 0x1c, r.as_mut_ptr().add(2), 8) == 0 };
        read.then_some(r)
    }
    fn count(&self, change: impl FnOnce(&mut Counts)) -> Counts {
        let mut counts = self.registration.counts.get();
        change(&mut counts);
        self.registration.counts.set(counts);
        counts
    }
    fn reset(&self) {
        let r = &self.registration;
        r.active.set(false);
        r.name.take();
        r.look.set(0);
        r.counts.take();
        r.press.take();
        r.pressed_at.set(0);
    }

    /// The game enters one of the functions that ask the player for something.
    fn enter(&self, m: Machine, function: u32) -> bool {
        let r = &self.registration;
        if !r.active.get() {
            return false;
        }
        let memory = m.memory;
        let caller = memory.get::<u64>(m.stack()).wrapping_sub(image(0));
        let card_read = (0x88_7880..0x88_7880 + 0x1990).contains(&caller);
        let card_entry = (0x88_b8b0..0x88_b8b0 + 0x4c8).contains(&caller);
        let state: u32 = memory.get(CARD_READ);
        let pass = self.pass();
        let answer = match function {
            /* the window with the terms of the arcade's card service: as when no window can be opened */
            0x4e_2b10 if card_read && state == 0x1f && memory.get::<u32>(m.general(RCX)) == 0x1a => {
                self.count(|c| c.terms_skipped += 1);
                say!(self, "portable.pc_registration: the card read's terms window (type 0x1a) is not opened: the PC creation screen replaces it; pass={pass}");
                None
            }
            /* the answer to it */
            0x4e_2280 if card_read && state == 0x20 && r.counts.get().terms_skipped != 0 => {
                if self.count(|c| c.terms_answered += 1).terms_answered == 1 {
                    say!(self, "portable.pc_registration: the terms answer read in card-read state 0x20 is \"agreed\" (0); pass={pass}");
                }
                Some(0)
            }
            /* the screen for the look, and what was chosen there */
            0x88_c270 if card_entry => {
                self.count(|c| c.gender_skipped += 1);
                say!(
                    self,
                    "portable.pc_registration: the gender screen is not started (CardEntryMain state {}); the creation screen chose {}; pass={pass}",
                    self.entry_state(memory).unwrap_or(99),
                    LOOKS[usize::from(r.look.get() != 0)]
                );
                None
            }
            0x88_d350 if card_entry => {
                self.count(|c| c.gender_answered += 1);
                Some(r.look.get().into())
            }
            /* the screen for the name, and what was written there */
            0x88_4880 if card_entry => {
                self.call(m, 0x7_0920, &[m.general(RDX)]); /* its argument, a text, is the function's to destroy */
                self.count(|c| c.name_skipped += 1);
                say!(self, "portable.pc_registration: the name screen is not started; pass={pass}");
                Some(1)
            }
            0x88_beb0 if card_entry => {
                let (to, name) = (m.general(RDX), r.name.borrow().clone());
                memory.set(to + 0x18, 15u64); /* an empty text */
                memory.set(to + 0x10, 0u64);
                memory.set(to, 0u8);
                self.call(m, 0x7_0fe0, &[to, name.as_ptr() as u64, name.count_bytes() as u64]);
                self.count(|c| c.name_answered += 1);
                say!(
                    self,
                    "portable.pc_registration: CardEntryMain reads the name \"{}\" ({} bytes) and gender word {} from the creation screen; pass={pass}",
                    name.to_string_lossy(),
                    memory.get::<u64>(to + 0x10),
                    r.look.get()
                );
                Some(to)
            }
            _ => return false,
        };
        if let Some(answer) = answer {
            m.set_general(RAX, answer);
        }
        m.set_stack(m.stack() + 8);
        true
    }

    /// The game's own checks of a name: its list of words, its characters, only blanks.
    fn check(&self, m: Machine, name: &CStr) {
        /* FGO_NAME_GAME_WORD and those after it */
        const CHECKS: [(u64, u32, &str); 3] =
            [(0xa6_f460, 4, "refused: NG word list (0xa6f460)"), (0xa7_1c80, 5, "refused: character check (0xa71c80)"), (0xa6_ff70, 6, "refused: blank (0xa6ff70)")];
        let refused = CHECKS.into_iter().find(|&(function, ..)| {
            /* each takes a text of its own */
            let mut text = [0u64, 0, 0, 15];
            let at = text.as_mut_ptr() as u64;
            self.call(m, 0x7_0fe0, &[at, name.as_ptr() as u64, name.count_bytes() as u64]);
            let refused = self.call(m, function, &[at]) & 0xff != 0;
            if m.memory.get::<u64>(at + 0x18) > 15 {
                self.call(m, 0x7_0920, &[at]);
            }
            refused
        });
        let (problem, result) = refused.map_or((0, "accepted by the game's checks"), |(_, problem, result)| (problem, result));
        say!(self, "portable.pc_registration name check \"{}\": {result}; pass={}", name.to_string_lossy(), self.pass());
        // SAFETY: see `log`.
        unsafe { (self.host.checked)(problem) }
    }

    /// What the registration waits for from the player.
    fn follow(&self, memory: Memory) {
        let r = &self.registration;
        let pass = self.pass();
        let c = r.counts.get();
        /* the game is shown again from its first summon on */
        if let Some(state) = self.entry_state(memory).filter(|&state| state >= 9)
            && c.name_answered != 0
            && self.phase() == STARTING
        {
            // SAFETY: see `log`.
            unsafe { (self.host.ready)() }
            say!(
                self,
                "portable.pc_registration: the original registration reached state {state} (first summon): the game is shown; terms {}/{}, yes taps {}, gender {}/{}, name {}/{}; pass={pass}",
                c.terms_skipped,
                c.terms_answered,
                c.yes_presses,
                c.gender_skipped,
                c.gender_answered,
                c.name_skipped,
                c.name_answered
            );
        }
        let answered = || memory.get::<u32>(CARD_WINDOW + 0xe4) != u32::MAX;
        let mut press = r.press.get();
        if press.step != 0 {
            /* down, held for three passes, up; then sixty passes for the answer before another press */
            if press.step <= 5 {
                self.point([DOWN, MOVE, MOVE, MOVE, UP][press.step as usize - 1], press);
                press.step += 1;
                r.press.set(press);
                r.pressed_at.set(pass);
                return;
            }
            if u64::from(pass) < u64::from(r.pressed_at.get()) + 60 && !answered() {
                return;
            }
            r.press.take();
        }
        /* "save this game data", when its window waits */
        let asks = memory.get::<u32>(CARD_READ) == 0xc && memory.get::<u32>(CARD_WINDOW + 0xe0) == 6 && memory.get::<u32>(CARD_WINDOW + 0x80) == 0x14;
        if !asks || answered() || c.yes_presses >= 6 {
            return;
        }
        let buttons: u64 = memory.get(CARD_WINDOW + 0xb0);
        if buttons == 0 || memory.get::<u32>(CARD_WINDOW + 0xb0 + 0x18) < 2 {
            return;
        }
        let Some(yes) = self.rectangle(buttons + 0x78).filter(|&yes| on_screen(yes)) else { return };
        r.press.set(Press::on(yes));
        let c = self.count(|c| c.yes_presses += 1);
        let [left, top, right, bottom] = yes;
        say!(
            self,
            "portable.pc_registration: \"save this game data\" (card info window kind 6) waits for input: its Yes button (entry 1, rectangle {left:.0},{top:.0}..{right:.0},{bottom:.0}) is pressed through InputService (#{}); pass={pass}",
            c.yes_presses
        );
    }

    /// Where the game's End Game button is, if it can be pressed now.
    fn end_button(&self, memory: Memory) -> Option<Press> {
        if self.phase() != IN_GAME {
            return None;
        }
        let get32 = |at: u64| memory.get::<u32>(at);
        let get64 = |at: u64| memory.get::<u64>(at);
        let mut mode = [0; 2];
        // SAFETY: see `log`.
        let known = unsafe { (self.host.mode)(&mut mode) } == 0;
        let (shown, wanted) = (get32(GIVE_UP + 0x84), get32(GIVE_UP + 0x88));
        let buttons = get64(GIVE_UP + 0xc0);
        let mut place = None;
        let missing = if !known || mode != [2, 7] {
            "not in the selector sub mode"
        } else if get32(GIVE_UP + 0x80) != 2 || memory.get::<u8>(GIVE_UP + 0xf0) != 0 || wanted == 3 || shown != wanted {
            "the End Game button is not waiting"
        } else if get64(WINDOWS + 0x90) != 0 || get64(WINDOWS + 0xe8) != get64(WINDOWS + 0xe0) {
            "an information window is open"
        } else if buttons == 0 || get32(GIVE_UP + 0xc0 + 0x18) == 0 {
            "no button group"
        } else {
            place = self.rectangle(buttons);
            "button group unreadable"
        };
        if place.is_none() {
            let noted = self.noted.get();
            self.noted.set(noted.wrapping_add(1));
            if noted < 24 {
                say!(
                    self,
                    "portable.frontend.return_to_menu not offered: {missing} (mode {}/{}, giveup state {} f0={} mode84={shown} mode88={wanted} window={:x} queued={} group={buttons:x} count={}) pass={}",
                    mode[0],
                    mode[1],
                    get32(GIVE_UP + 0x80),
                    memory.get::<u8>(GIVE_UP + 0xf0),
                    get64(WINDOWS + 0x90),
                    get64(WINDOWS + 0xe8).wrapping_sub(get64(WINDOWS + 0xe0)),
                    get32(GIVE_UP + 0xc0 + 0x18),
                    self.pass()
                );
            }
        }
        /* the game keeps no rectangle for this one: then its place on the game's own screen */
        place.map(|r| Press::on(if on_screen(r) { r } else { [8.0, 8.0, 88.0, 72.0] }))
    }
    /// The next step of the press on it.
    fn leave(&self, memory: Memory) {
        let mut press = self.leaving.get();
        match press.step {
            0 => return,
            1 => {
                let Some(place) = self.end_button(memory) else {
                    self.leaving.set(Press { step: 0, ..press });
                    say!(self, "portable.frontend.return_to_menu: the End Game button is not live any more; nothing pressed pass={}", self.pass());
                    return;
                };
                press = place;
                self.point(DOWN, press);
                say!(self, "portable.frontend.return_to_menu: End Game button pressed at ({},{}) through InputService pass={}", press.x, press.y, self.pass());
            }
            4 => {
                self.point(UP, press);
                say!(self, "portable.frontend.return_to_menu: released; GAME_GIVEUP state {} pass={}", memory.get::<u32>(GIVE_UP + 0x80), self.pass());
            }
            _ => self.point(MOVE, press),
        }
        press.step = (press.step + 1) % 5;
        self.leaving.set(press);
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// The host's functions are what `guest_creation.h` says, and `entry` can be read until `fgo_creation_destroy`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_create(host: *const Host) -> *mut Creation {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Creation { host, registration: Registration::default(), to_check: Cell::default(), leaving: Cell::default(), noted: Cell::default() }))
    }
    /// # Safety
    /// `c` is null or from `fgo_creation_create`, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_destroy(c: *mut Creation) {
        if !c.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(c) });
        }
    }
    /// # Safety
    /// `c` is from `fgo_creation_create`, on the game's main thread; `text` is a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_start(c: *const Creation, text: *const c_char, look: u32) {
        // SAFETY: the caller's.
        let (c, text) = unsafe { (&*c, CStr::from_ptr(text)) };
        c.reset();
        c.registration.name.replace(name(text));
        c.registration.look.set(look);
        c.registration.active.set(true);
    }
    /// # Safety
    /// `c` as in `fgo_creation_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_stop(c: *const Creation) {
        // SAFETY: the caller's.
        unsafe { &*c }.registration.active.set(false);
    }
    /// # Safety
    /// `c` as in `fgo_creation_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_reset(c: *const Creation) {
        // SAFETY: the caller's.
        unsafe { &*c }.reset();
    }
    /// # Safety
    /// As `fgo_creation_start`; `text` can also be null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_check(c: *const Creation, text: *const c_char) {
        // SAFETY: the caller's.
        let (c, text) = unsafe { (&*c, if text.is_null() { c"" } else { CStr::from_ptr(text) }) };
        c.to_check.set(Some(name(text)));
    }
    /// # Safety
    /// `c` as in `fgo_creation_start`; `cpu` is the calling thread's state, whose stack begins with a return address.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_call(c: *const Creation, cpu: *mut Cpu, function: u32) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*c).enter(Machine::new(cpu), function) }.into()
    }
    /// # Safety
    /// `c` as in `fgo_creation_start`; the game's memory is there.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_can_leave(c: *const Creation) -> u32 {
        // SAFETY: the caller's.
        unsafe { (*c).end_button(Memory::open()) }.is_some().into()
    }
    /// # Safety
    /// `c` as in `fgo_creation_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_leave(c: *const Creation) {
        // SAFETY: the caller's.
        let leaving = unsafe { &(*c).leaving };
        leaving.set(Press { step: 1, ..leaving.get() });
    }
    /// # Safety
    /// As `fgo_creation_call`, between two of the game's functions.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_creation_pass(c: *const Creation, cpu: *mut Cpu) {
        // SAFETY: the caller's.
        let (c, m) = unsafe { (&*c, Machine::new(cpu)) };
        if let Some(name) = c.to_check.take() {
            c.check(m, &name);
        }
        if c.registration.active.get() {
            c.follow(m.memory);
        }
        c.leave(m.memory);
    }
}
