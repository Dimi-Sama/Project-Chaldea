//! What touches the screen in the player's place (contract: `src/guest/boot/executor/guest_gestures.h`; what each of the
//! game's objects is, is in `guest_gestures.inc`). It only looks, and touches as the mouse does.
mod registration;
mod reports;

use super::eh::machine::{Cpu, Machine, RCX, RDX};
use registration::Registration;
use reports::Reports;
use std::{
    ffi::{CString, c_char},
    fmt::Arguments,
};

const IMAGE: u64 = 0x1_4000_0000;
const IMAGE_SIZE: u64 = 0x203_9000;

const DOWN: u32 = 1;
const MOVE: u32 = 2;
const UP: u32 = 3;

const CLICK: u32 = 1;
const TERMS: u32 = 2;
const RETURNING: u32 = 4;
const BATTLE: u32 = 8;

/// `fgo_gestures_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    passes: unsafe extern "C" fn() -> u32,
    read: unsafe extern "C" fn(u64, *mut u8, u32) -> u32,
    touch: unsafe extern "C" fn(u32, u32, u32),
    captures: unsafe extern "C" fn(u32, u32, u32),
    presents: unsafe extern "C" fn() -> u64,
    captured: unsafe extern "C" fn() -> u32,
    mode: unsafe extern "C" fn(*mut u32) -> u32,
    card_entry: *const u64,
    tests: u32,
}
// SAFETY (all of them): `fgo_gestures_create`'s caller promises that the host's functions can be called.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn presents(&self) -> u64 {
        unsafe { (self.presents)() }
    }
    fn captured(&self) -> bool {
        unsafe { (self.captured)() != 0 }
    }
    /// Images for the test's report, unless some are due already.
    fn captures(&self, stride: u32, burst: u32, replace: bool) {
        unsafe { (self.captures)(stride, burst, replace.into()) }
    }
    fn touch(&self, kind: u32, [x, y]: [u16; 2]) {
        unsafe { (self.touch)(kind, x.into(), y.into()) }
    }
    /// Main, sub and the sub mode's phase.
    fn mode(&self) -> Option<[u32; 3]> {
        let mut mode = [0; 3];
        unsafe { (self.mode)(mode.as_mut_ptr()) != 0 }.then_some(mode)
    }
    /// The game's registration of a new player, once it was seen.
    fn card_entry(&self) -> Option<u64> {
        Some(unsafe { *self.card_entry }).filter(|task| *task != 0)
    }
    fn tests(&self, which: u32) -> bool {
        self.tests & which != 0
    }
    /// What is there, if it can be read.
    fn bytes<const N: usize>(&self, at: u64) -> Option<[u8; N]> {
        let mut bytes = [0; N];
        unsafe { (self.read)(at, bytes.as_mut_ptr(), N as u32) != 0 }.then_some(bytes)
    }
    fn text(&self, at: u64, bytes: usize) -> Option<Vec<u8>> {
        let mut text = vec![0; bytes];
        (bytes == 0 || unsafe { (self.read)(at, text.as_mut_ptr(), bytes as u32) != 0 }).then_some(text)
    }
    fn get8(&self, at: u64) -> Option<u8> {
        self.bytes(at).map(|[b]| b)
    }
    fn get32(&self, at: u64) -> Option<u32> {
        self.bytes(at).map(u32::from_le_bytes)
    }
    fn get64(&self, at: u64) -> Option<u64> {
        self.bytes(at).map(u64::from_le_bytes)
    }
    fn floats(&self, at: u64) -> Option<[f32; 2]> {
        self.get64(at).map(|v| [v, v >> 32].map(|v| f32::from_bits(v as u32)))
    }
    /// A button's corners, if both lie on the game's screen of 1920x1080.
    fn button(&self, entry: u64) -> Option<(Rectangle, bool)> {
        let ([x0, y0], [x1, y1]) = (self.floats(entry + 0x10)?, self.floats(entry + 0x1c)?);
        Some((Rectangle([x0, y0, x1, y1]), x0 >= 0.0 && y0 >= 0.0 && x1 <= 1919.0 && y1 <= 1079.0 && x0 < x1 && y0 < y1))
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }
use say;

struct Rectangle([f32; 4]);
impl Rectangle {
    /// Its middle, as the pointer says it.
    fn middle(&self) -> [u16; 2] {
        let [x0, y0, x1, y1] = self.0;
        [(x0 + x1, 1919.0), (y0 + y1, 1079.0)].map(|(sum, most)| (f64::from(sum) * 0.5 * 65535.0 / most) as u16)
    }
}
impl std::fmt::Display for Rectangle {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        let [x0, y0, x1, y1] = self.0;
        write!(f, "({x0:.2},{y0:.2},{x1:.2},{y1:.2})")
    }
}
/// A place of the game's screen of 1920x1080, as the pointer says it.
fn place([x, y]: [u32; 2]) -> [u16; 2] {
    [(x * 65535 / 1919) as u16, (y * 65535 / 1079) as u16]
}
const MIDDLE: [u16; 2] = [32768; 2];

/// A touch that is held for twelve passes, long enough for any of the game's buttons.
#[derive(Default)]
struct Press {
    /// 0 none yet; 1 the next pass begins it, 14 the next one ends it.
    stage: u32,
    at: [u16; 2],
}
impl Press {
    const LAST: u32 = 14;
    fn over(&self) -> bool {
        self.stage > Self::LAST
    }
    /// One pass further. What it did, unless it only held.
    fn step(&mut self, host: &Host) -> Option<u32> {
        let kind = match self.stage {
            1 => DOWN,
            Self::LAST => UP,
            _ => MOVE,
        };
        host.touch(kind, self.at);
        self.stage += 1;
        Some(kind).filter(|k| *k != MOVE)
    }
}

/// Which touch areas the game tests, for a while after a test's touch.
#[derive(Default)]
struct Trace {
    until: u32,
    lines: u32,
    seen: Vec<u64>,
}
impl Trace {
    fn arm(&mut self, until: u32) {
        self.until = until;
        self.seen.clear();
    }
    /// The game tests a touch area.
    fn look(&mut self, host: &Host, m: Machine) {
        let pass = host.passes();
        if self.until == 0 || pass >= self.until || self.lines >= 260 {
            return;
        }
        let (area, point) = (m.general(RCX), m.general(RDX));
        if self.seen.len() >= 96 || self.seen.contains(&area) {
            return;
        }
        self.seen.push(area);
        self.lines += 1;
        let real = |at: u64| f32::from_bits(m.memory.get(at));
        let number = |at: u64| m.memory.get::<u32>(at);
        let table: u64 = m.memory.get(area);
        let table = table.wrapping_sub(if table.wrapping_sub(IMAGE) < IMAGE_SIZE { IMAGE } else { 0 }) as u32;
        say!(
            host,
            "portable.touch_probe frame={pass} area={area:x} vt={table:x} pt=({:.1},{:.1}) a10=({:.1},{:.1}) a18={:.1} a1c=({:.1},{:.1}) mode={} flags={:x} cur_mode={}",
            real(point),
            real(point + 4),
            real(area + 0x10),
            real(area + 0x14),
            real(area + 0x18),
            real(area + 0x1c),
            real(area + 0x20),
            number(area + 0x24),
            number(area + 0x20),
            number(IMAGE + 0x1c1_5a70)
        );
    }
}

/// `fgo_gestures_now`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Now {
    title_ready: u32,
    returning: u32,
    start: u32,
}
/// `fgo_gestures_facts`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Facts {
    clicked: u32,
    terms_start: u32,
    terms_events: u32,
    terms_done: u32,
    selector: u64,
}

/// The returning Master's dialog (its task 88e3f0, state +0x80, result +0x84, two buttons at +0x88): "continue" is the first.
struct Returning {
    task: u64,
    state: [u32; 2],
    selector: u64,
    ready: Option<u32>,
    press: Press,
    /// The game took the answer: its selector went from 3 to 8.
    verified: bool,
}
impl Returning {
    fn new() -> Self {
        Self { task: 0, state: [u32::MAX; 2], selector: 0, ready: None, press: Press::default(), verified: false }
    }
    fn update(&mut self, host: &Host, m: Machine) {
        self.task = m.general(RCX);
        let now = [0x80, 0x84].map(|o| m.memory.get(self.task + o));
        let [[state, result], [new_state, new_result]] = [self.state, now];
        if now != self.state {
            self.state = now;
            let (task, pass) = (self.task, host.passes());
            say!(host, "portable.returning_task update=88e3f0 object={task:x} state={state}->{new_state} result={result}->{new_result} pass={pass}");
        }
    }
    fn pass(&mut self, host: &Host) {
        let pass = host.passes();
        /* a checked read is dear on Linux: none once it is over */
        if self.task == 0 || self.selector == 0 || self.verified && self.press.over() {
            return;
        }
        let (Some(state), Some(selector)) = (host.get32(self.task + 0x80), host.get32(self.selector + 0x20)) else { return };
        if self.press.stage == 0 {
            let button = Some(state == 0x14 && selector == 3).filter(|open| *open).and_then(|_| {
                let (entries, count) = (host.get64(self.task + 0x88)?, host.get32(self.task + 0xa0)?);
                let (button, good) = host.button(entries).filter(|_| count == 2 && entries != 0)?;
                good.then_some((entries, count, button))
            });
            let Some((entries, count, button)) = button else {
                self.ready = None;
                return;
            };
            let ready = *self.ready.get_or_insert(pass);
            /* a test wants the dialog in one of its images */
            if ready == pass || pass < ready.wrapping_add(120) || host.tests(RETURNING) && !host.captured() {
                return;
            }
            self.press = Press { stage: 1, at: button.middle() };
            let (task, [x, y]) = (self.task, self.press.at);
            say!(
                host,
                "portable.returning_fixture start frame={pass} task={task:x} entries={entries:x} count={count} rectangle0={button} normalized=({x},{y})"
            );
        }
        if self.press.over() {
            return;
        }
        if self.press.stage > 1 && (self.verified || state != 0x14) {
            self.press.stage = Press::LAST;
        }
        if let Some(kind) = self.press.step(host) {
            say!(host, "portable.returning_fixture input kind={kind} frame={pass} task_state={state} selector={selector}");
        }
    }
}

/// The window where GP is bought (state +0x80, mode +0x90, six buttons at +0x1f0), for a test.
#[derive(Default)]
struct Purchase {
    window: u64,
    ready: Option<u32>,
    press: Press,
    noted: bool,
}
impl Purchase {
    fn pass(&mut self, host: &Host) {
        let (pass, window) = (host.passes(), self.window);
        if window == 0 || self.press.over() {
            return;
        }
        let Some(state) = host.get32(window + 0x80) else { return };
        if self.press.stage == 0 {
            if state != 4 {
                self.ready = None;
                return;
            }
            let ready = *self.ready.get_or_insert(pass);
            if ready == pass || pass < ready.wrapping_add(120) {
                return;
            }
            let option = match std::env::var_os("FGO_PORTABLE_OWNED_GP_OPTION") {
                Some(v) if v == "1" => 1,
                Some(v) if v == "2" => 2,
                _ => 0,
            };
            let place = || Some((host.get64(window + 0x1f0)?, host.get32(window + 0x208)?, host.get32(window + 0x90)?));
            let Some((entries, 6, mode @ 0..=1)) = place().filter(|p| p.0 != 0) else { return };
            let Some((button, good)) = host.button(entries + u64::from(3 * mode + option) * 0x78) else { return };
            if !good {
                if !std::mem::replace(&mut self.noted, true) {
                    say!(host, "portable.gp_fixture option {option} has no touch rectangle {button}: no tap");
                }
                return;
            }
            self.press = Press { stage: 1, at: button.middle() };
            let [x, y] = self.press.at;
            say!(host, "portable.gp_fixture start frame={pass} window={window:x} mode={mode} option={option} rectangle={button} normalized=({x},{y})");
        }
        if self.press.stage > 1 && state != 4 {
            self.press.stage = Press::LAST;
        }
        if let Some(kind) = self.press.step(host) {
            say!(host, "portable.gp_fixture input kind={kind} frame={pass} window_state={state}");
        }
    }
}

/// The touch that leaves the game's title. In the attract film one brings the title back first.
#[derive(Default)]
struct Title {
    held: bool,
    /// When it began, or ended.
    at: Option<u64>,
    taps: u64,
}
impl Title {
    fn pass(&mut self, host: &Host, ready: bool) {
        let pass = u64::from(host.passes());
        let since = self.at.map(|at| pass.wrapping_sub(at));
        if self.held {
            if since >= Some(2) {
                host.touch(UP, MIDDLE);
                self.held = false;
                self.at = Some(pass);
            }
            return;
        }
        if since.is_some_and(|s| s < 90) || !ready {
            return;
        }
        let Some([1, sub, phase]) = host.mode() else { return };
        if !matches!((sub, phase), (5, 1) | (6, _)) {
            return;
        }
        host.touch(DOWN, MIDDLE);
        self.held = true;
        self.at = Some(pass);
        self.taps += 1;
        let taps = self.taps;
        say!(host, "portable.frontend.title_tap {taps} at attract sub mode {sub} phase {phase} through InputService; pass={pass}");
    }
}

/// `FGO_GESTURES_CLICK`: one click on the title.
#[derive(Default)]
struct Click {
    at: Option<u32>,
    released: bool,
}
impl Click {
    fn pass(&mut self, host: &Host, ready: bool) {
        if self.at.is_none() && ready && host.mode() == Some([1, 5, 1]) {
            host.touch(DOWN, MIDDLE);
            self.at = Some(host.passes());
            say!(host, "portable.input.owned_fixture queued DOWN through InputService at original Advertise");
        }
        if self.at.is_some_and(|at| host.passes() >= at + 2) && !self.released {
            host.touch(UP, MIDDLE);
            self.released = true;
            say!(host, "portable.input.owned_fixture queued UP after one HELD frame");
        }
    }
}

/// The first summon's presentation (state +0x10), the card printer and the queue; a test touches where it asks for that.
struct Summon {
    /// The presentation, the printer, the queue.
    last: [u32; 3],
    lines: u32,
    touching: bool,
    taps: u32,
}
impl Summon {
    fn look(&mut self, host: &Host, m: Machine) {
        let get = |at: u64| m.memory.get::<u32>(at);
        let (task, pass) = (m.general(RCX), host.passes());
        let behind = |at: u64, o: u64| if at == 0 { 0 } else { m.memory.get(at + o) };
        let data: u64 = behind(m.memory.get(IMAGE + 0x1f1_2d98), 0x50);
        let [queue, history] = [0xd84, 0x1a08].map(|o| if data == 0 { 0 } else { get(data + o) });
        let (state, printer) = (get(task + 0x10), get(IMAGE + 0x1f1_2d70));
        let now = [state, printer, queue];
        let last = std::mem::replace(&mut self.last, now);
        if last != now && self.lines < 200 {
            self.lines += 1;
            say!(host, "portable.first_summon state {}->{state} printer_manager={printer} summon_queue={queue} history={history} pass={pass}", last[0]);
        }
        if !host.tests(BATTLE) {
            return;
        }
        if state == 9 && last[0] != 9 {
            host.captures(45, 40, true);
            say!(host, "portable.battle_fixture private captures of what follows the presentation start at present {}", host.presents() + 1);
        }
        let middle = place([960, 540]);
        let kind = match ((3..=5).contains(&state), pass % 120, self.touching) {
            (true, 0, false) => DOWN,
            (true, 1..5, true) => MOVE,
            (true, 5.., true) | (false, _, true) => UP,
            _ => return,
        };
        host.touch(kind, middle);
        self.touching = kind != UP;
        if kind == DOWN {
            self.taps += 1;
            if self.taps <= 12 {
                let taps = self.taps;
                say!(host, "portable.battle_fixture pointer: presentation tap #{taps} at the screen centre, first-summon state {state} pass={pass}");
            }
        }
    }
}

/// One of `FGO_PORTABLE_OWNED_TAPS`: a touch, or a pull to a second place.
struct Gesture {
    /// The mode whose beginning it waits for, else the end of the selector.
    after: Option<[i64; 2]>,
    passes: u32,
    from: [i64; 2],
    to: Option<[i64; 2]>,
}
/// Reads numbers as the C library does: without one it is 0, and nothing was read.
struct Text<'a>(&'a [u8]);
impl Text<'_> {
    fn whole(&mut self) -> i64 {
        let text = self.0.trim_ascii_start();
        let sign = usize::from(matches!(text.first(), Some(b'-' | b'+')));
        let digits = text[sign..].iter().take_while(|c| c.is_ascii_digit()).count();
        if digits == 0 {
            return 0;
        }
        let (number, rest) = text.split_at(sign + digits);
        self.0 = rest;
        str::from_utf8(number).ok().and_then(|n| n.parse().ok()).unwrap_or(i64::MAX)
    }
    fn real(&mut self) -> Option<f64> {
        let text = self.0.trim_ascii_start();
        let most = text.iter().take_while(|c| c.is_ascii_digit() || b"+-.eE".contains(c)).count();
        let (end, value) = (1..=most).rev().find_map(|n| Some((n, str::from_utf8(&text[..n]).ok()?.parse().ok()?)))?;
        self.0 = &text[end..];
        Some(value)
    }
    /// Whether this is next; then it is read.
    fn is(&mut self, sign: u8) -> bool {
        let next = self.0.first() == Some(&sign);
        self.0 = &self.0[next.into()..];
        next
    }
    fn gesture(&mut self) -> Option<Gesture> {
        let after = if self.is(b'@') {
            let main = self.whole();
            let sub = self.is(b'.').then(|| self.whole())?;
            Some(self.is(b'+').then_some([main, sub])?)
        } else {
            None
        };
        let seconds = self.real()?;
        let from = [self.is(b':').then(|| self.whole())?, self.is(b':').then(|| self.whole())?];
        let to = if self.is(b':') { Some([self.whole(), self.is(b':').then(|| self.whole())?]) } else { None };
        let on_screen = |[x, y]: [i64; 2]| (0..1920).contains(&x) && (0..1080).contains(&y);
        let good = (0.0..=3600.0).contains(&seconds) && on_screen(from) && to.is_none_or(on_screen);
        good.then_some(Gesture { after: after.filter(|a| a[0] >= 0), passes: (seconds * 60.0) as u32, from, to })
    }
}
/// `FGO_PORTABLE_OWNED_TAPS`: "seconds:x:y[:x2:y2]", or "@main.sub+seconds:...", with commas between them.
struct Script {
    gestures: Option<Vec<Gesture>>,
    next: usize,
    stage: u32,
    anchor: Option<([i64; 2], u32)>,
    /// Main, sub and the pass in which the game entered it.
    modes: Vec<[u32; 3]>,
    /// The modes before this one were entered before the last gesture.
    floor: usize,
}
impl Script {
    fn read(host: &Host) -> Vec<Gesture> {
        let text = std::env::var_os("FGO_PORTABLE_OWNED_TAPS").unwrap_or_default().into_encoded_bytes();
        let mut text = Text(&text);
        let mut gestures = Vec::new();
        while !text.0.is_empty() && gestures.len() < 64 {
            let Some(gesture) = text.gesture() else { break };
            gestures.push(gesture);
            if !text.is(b',') {
                break;
            }
        }
        if !gestures.is_empty() {
            let count = gestures.len();
            say!(host, "portable.tap_fixture {count} scripted gesture(s) armed (test only; timed from the end of the entry selector)");
        }
        gestures
    }
    fn pass(&mut self, host: &Host, selected: Option<u32>, trace: &mut Trace) {
        let gestures = self.gestures.get_or_insert_with(|| Self::read(host));
        let (Some(gesture), Some(selected)) = (gestures.get(self.next), selected) else { return };
        let pass = host.passes();
        if self.stage == 0 {
            let base = match gesture.after {
                None => {
                    self.anchor = None;
                    selected
                }
                Some(mode) if self.anchor.is_some_and(|a| a.0 == mode) => self.anchor.map_or(0, |a| a.1),
                Some(mode @ [main, sub]) => {
                    let Some(entered) = self.modes[self.floor..].iter().find(|m| [m[0], m[1]].map(i64::from) == mode) else { return };
                    let base = entered[2];
                    self.anchor = Some((mode, base));
                    say!(host, "portable.tap_fixture anchor main {main} sub {sub} entered at pass {base}");
                    base
                }
            };
            if pass < base.wrapping_add(gesture.passes) {
                return;
            }
            self.stage = 1;
        }
        let [hold, moves] = if gesture.to.is_some() { [8, 24] } else { [2, 0] };
        let last = 1 + hold + moves + hold + 1;
        let far = match self.stage.saturating_sub(1 + hold) {
            0 => 0.0,
            n if n >= moves => 1.0,
            n => f64::from(n) / f64::from(moves),
        };
        let ([x, y], to) = (gesture.from, gesture.to.unwrap_or(gesture.from));
        let at = |from: i64, to: i64, most: i64| ((from + ((to - from) as f64 * far) as i64) * 65535 / most) as u16;
        let kind = match self.stage {
            1 => DOWN,
            n if n == last => UP,
            _ => MOVE,
        };
        host.touch(kind, [at(x, to[0], 1919), at(y, to[1], 1079)]);
        if kind == DOWN {
            let (what, rest) = if gesture.to.is_some() { ("drag", " (moving to the second point)") } else { ("tap", "") };
            say!(host, "portable.tap_fixture {what} #{} at ({x},{y}){rest} frame={pass}", self.next + 1);
            trace.arm(pass.wrapping_add(8));
            trace.lines = 0;
            /* one image now, one after 1.5 s */
            host.captures(90, 181, false);
        }
        self.stage += 1;
        if self.stage > last {
            self.stage = 0;
            self.next += 1;
            self.floor = self.modes.len();
        }
    }
}

/// `fgo_gestures`
pub struct Gestures {
    host: Host,
    returning: Returning,
    /// The selector's last state, and the first pass in which it was done.
    selector: u32,
    selected: Option<u32>,
    buttons: u32,
    reports: Reports,
    purchase: Purchase,
    title: Title,
    click: Click,
    summon: Summon,
    registration: Registration,
    trace: Trace,
    script: Script,
}
impl Gestures {
    fn enter(&mut self, function: u32, m: Machine) {
        let Self { host, returning, .. } = self;
        match function {
            0x88_71f0 => self.summon.look(host, m),
            0x88_e3f0 => {
                returning.update(host, m);
                if host.tests(RETURNING) {
                    if returning.state[0] == 0x28 {
                        self.reports.waiting(host, returning.task);
                    }
                    self.reports.animation(host, returning.task, returning.state[0]);
                }
            }
            0x3b_b790 => {
                let buttons = m.general(RCX);
                if !host.tests(RETURNING) || returning.task == 0 || buttons != returning.task + 0x88 {
                    return;
                }
                let entries: u64 = m.memory.get(buttons);
                if entries == 0 || m.memory.get::<u32>(buttons + 0x18) != 2 {
                    return;
                }
                let [first, second] = [0x50, 0x78 + 0x50].map(|o| u32::from(m.memory.get::<u8>(entries + o)));
                let flags = first | second << 8;
                if flags != 0 && flags != self.buttons {
                    let pass = host.passes();
                    say!(host, "portable.returning_fixture original button scan flags0={first} flags1={second} pass={pass}");
                }
                self.buttons = flags;
            }
            0xdd_0900 => self.trace.look(host, m),
            0x87_9c10 => self.purchase.window = m.general(RCX),
            0x88_d660 => {
                returning.selector = m.general(RCX);
                let state: u32 = m.memory.get(returning.selector + 0x20);
                let last = std::mem::replace(&mut self.selector, state);
                let pass = host.passes();
                if state == 0x12 && self.selected.is_none() {
                    self.selected = Some(pass);
                }
                let pressed = returning.press.stage != 0 && returning.task != 0;
                if last == 3 && state == 8 && pressed && m.memory.get::<u32>(returning.task + 0x84) == 1 {
                    returning.verified = true;
                    say!(host, "portable.returning_fixture VERIFIED original selector 3->8 task_result=1 pass={pass}");
                }
            }
            _ => {}
        }
    }
    fn pass(&mut self, now: &Now) {
        let host = &self.host;
        let ready = now.title_ready != 0;
        if host.tests(CLICK) {
            self.click.pass(host, ready);
        }
        if host.tests(TERMS) {
            self.registration.pass(host, &mut self.trace);
        }
        if now.returning != 0 {
            self.returning.pass(host);
        }
        if host.tests(RETURNING) {
            self.purchase.pass(host);
        }
        if now.start != 0 || self.title.held {
            self.title.pass(host, ready);
        }
    }
    fn receipt(&self) -> String {
        let Returning { task, state: [state, result], press, verified, .. } = &self.returning;
        let sample = self.reports.sample().map(|n| n.to_string()).join(",");
        let stages = press.stage;
        format!(
            "{{\"fixture\":\"OWNED_INPUTSERVICE_RETURNING_CONTINUE\",\"taskUpdateRva\":\"88e3f0\",\"selectorRva\":\"88d660\",\"task\":\"{task:x}\",\"gestureStages\":{stages},\"taskState\":{state},\"taskResult\":{result},\"selector3To8\":{verified},\"guestStateWrites\":false,\"waitSample\":[{sample}]}}\n"
        )
    }
}

mod exports {
    use super::*;

    /// # Safety
    /// The host's functions and pointer are what `guest_gestures.h` says, until `fgo_gestures_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_create(host: *const Host) -> *mut Gestures {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Gestures {
            host,
            returning: Returning::new(),
            selector: u32::MAX,
            selected: None,
            buttons: 0,
            reports: Reports::new(),
            purchase: Purchase::default(),
            title: Title::default(),
            click: Click::default(),
            summon: Summon { last: [u32::MAX; 3], lines: 0, touching: false, taps: 0 },
            registration: Registration::default(),
            trace: Trace::default(),
            script: Script { gestures: None, next: 0, stage: 0, anchor: None, modes: Vec::new(), floor: 0 },
        }))
    }
    /// # Safety
    /// `gestures` is from `fgo_gestures_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_destroy(gestures: *mut Gestures) {
        if !gestures.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(gestures) });
        }
    }
    /// # Safety
    /// `gestures` is from `fgo_gestures_create`, used by one thread; so for all that follow.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_reset(gestures: *mut Gestures) {
        // SAFETY: the caller's.
        let gestures = unsafe { &mut *gestures };
        gestures.returning = Returning::new();
        (gestures.title.held, gestures.title.at) = (false, None);
    }
    /// # Safety
    /// See `fgo_gestures_reset`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_end(gestures: *mut Gestures) {
        // SAFETY: the caller's.
        let title = unsafe { &mut (*gestures).title };
        (title.held, title.at) = (false, None);
    }
    /// # Safety
    /// See `fgo_gestures_reset`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_mode(gestures: *mut Gestures, main: u32, sub: u32) {
        // SAFETY: the caller's.
        let gestures = unsafe { &mut *gestures };
        if gestures.script.modes.len() < 1024 {
            gestures.script.modes.push([main, sub, gestures.host.passes()]);
        }
    }
    /// # Safety
    /// See `fgo_gestures_reset`; `cpu` is the calling thread's state, in the function that is named.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_enter(gestures: *mut Gestures, cpu: *mut Cpu, function: u32) {
        // SAFETY: the caller's.
        unsafe { (*gestures).enter(function, Machine::new(cpu)) }
    }
    /// # Safety
    /// See `fgo_gestures_reset`; the game's image is there.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_pass(gestures: *mut Gestures, now: *const Now) {
        // SAFETY: the caller's.
        unsafe { (*gestures).pass(&*now) }
    }
    /// # Safety
    /// See `fgo_gestures_reset`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_script(gestures: *mut Gestures) {
        // SAFETY: the caller's.
        let Gestures { host, script, selected, trace, .. } = unsafe { &mut *gestures };
        script.pass(host, *selected, trace);
    }
    /// # Safety
    /// See `fgo_gestures_reset`; `out` can be written.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_get(gestures: *const Gestures, out: *mut Facts) {
        // SAFETY: the caller's.
        unsafe {
            let Gestures { registration, returning, click, .. } = &*gestures;
            let [terms_start, terms_events, terms_done] = registration.progress();
            out.write(Facts { clicked: click.at.is_some().into(), terms_start, terms_events, terms_done, selector: returning.selector });
        }
    }
    /// # Safety
    /// See `fgo_gestures_reset`; `out` has `room` bytes, at least one.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_gestures_receipt(gestures: *const Gestures, out: *mut u8, room: u32) -> u32 {
        // SAFETY: the caller's.
        unsafe {
            let text = (*gestures).receipt();
            let kept = text.len().min(room as usize - 1);
            out.copy_from_nonoverlapping(text.as_ptr(), kept);
            out.add(kept).write(0);
            text.len() as u32
        }
    }
}
