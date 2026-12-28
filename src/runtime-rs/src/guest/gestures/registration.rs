//! `FGO_GESTURES_TERMS`: a new player's way through the game's registration (terms, save, gender, name), touched step by step.
use super::super::eh::machine::Memory;
use super::{DOWN, Host, IMAGE, MOVE, Trace, UP, place, say};
use std::collections::VecDeque;

/// The card reader's screens (state +0x80).
const READER: u64 = IMAGE + 0x1c5_85e0;
/// The game's windows: the one that is open at +0x90, whose state is at +0x318 and kind at +0x640.
const WINDOWS: u64 = IMAGE + 0x1c3_cd60;
/// The choice of a gender (state +0x80).
const GENDER: u64 = IMAGE + 0x1c5_8920;

const AGREE: [u32; 2] = [1210, 848];
const YES: [u32; 2] = [1160, 690];
const MALE: [u32; 2] = [770, 575];
/// The katakana, two of them, and "done".
const NAME: [[u32; 2]; 3] = [[210, 625], [768, 532], [672, 532]];
const DONE: [u32; 2] = [960, 975];
/// The two touch areas of a window's buttons, which are not where they are drawn; then the middle.
const LEFT: [u32; 2] = [708, 849];
const RIGHT: [u32; 2] = [1212, 849];
const CENTRE: [u32; 2] = [960, 849];

/// A touch of one pass, or none.
type Event = Option<(u32, [u16; 2])>;

#[derive(Clone, Copy, Default, PartialEq, PartialOrd)]
enum Step {
    #[default]
    Terms,
    Save,
    Gender,
    /// A gender was touched: a window asks whether that is right.
    GenderAsked,
    Name,
    NameAsked,
}
/// Since when something is as it is.
#[derive(Default)]
struct Since(Option<u32>);
impl Since {
    /// Whether it has been for `passes`.
    fn lasts(&mut self, holds: bool, pass: u32, passes: u32) -> bool {
        if !holds {
            self.0 = None;
            return false;
        }
        pass >= self.0.get_or_insert(pass).wrapping_add(passes)
    }
}

#[derive(Default)]
pub struct Registration {
    events: VecDeque<Event>,
    step: Step,
    since: Since,
    /// The state of the window that asks, and the tries to answer it.
    window: Option<u32>,
    tries: usize,
    /// The first pass of the script, how many touches it has made, and whether the terms are through.
    start: u32,
    count: u32,
    done: bool,
    /// What the report last told.
    told: Option<[u32; 24]>,
    lines: u32,
}
impl Registration {
    pub fn progress(&self) -> [u32; 3] {
        [self.start, self.count, self.done.into()]
    }
    pub fn pass(&mut self, host: &Host, trace: &mut Trace) {
        // SAFETY: only objects of the game's image and what they point to, on its main thread.
        let memory = unsafe { Memory::open() };
        self.report(host, memory);
        self.script(host, memory, trace);
    }
    fn press(&mut self, at: [u32; 2], held: usize) {
        self.events.push_back(Some((DOWN, place(at))));
        self.events.extend(std::iter::repeat_n(Some((MOVE, place(at))), held));
        self.events.push_back(Some((UP, place(at))));
    }
    fn pull(&mut self, x: u32, from: u32, to: u32, steps: i32) {
        self.events.push_back(Some((DOWN, place([x, from]))));
        self.events.extend([Some((MOVE, place([x, from]))); 2]);
        for i in 1..=steps {
            let y = from as i32 + (to as i32 - from as i32) * i / steps;
            self.events.extend([Some((MOVE, place([x, y as u32]))); 2]);
        }
        self.events.push_back(Some((UP, place([x, to]))));
        self.wait(20);
    }
    fn wait(&mut self, passes: usize) {
        self.events.extend(std::iter::repeat_n(None, passes));
    }

    fn script(&mut self, host: &Host, memory: Memory, trace: &mut Trace) {
        let pass = host.passes();
        let get = |at: u64| memory.get::<u32>(at);
        let window = || Some(memory.get::<u64>(WINDOWS + 0x90)).filter(|w| *w != 0);
        if self.start == 0 {
            if !self.since.lasts(get(READER + 0x80) == 0x20, pass, 200) {
                return;
            }
            self.since.0 = None;
            self.pull(1562, 435, 745, 16); /* the bar to the end */
            for _ in 0..6 {
                self.pull(960, 690, 420, 12); /* the text upwards */
            }
            self.wait(60);
            self.press(AGREE, 2);
            self.start = pass;
            let count = self.events.len();
            say!(host, "portable.terms_fixture start frame={pass} script={count} events (test fixture; state 0x20 for 200 frames)");
        }
        if self.events.is_empty() {
            if !std::mem::replace(&mut self.done, true) {
                say!(host, "portable.terms_fixture done frame={pass}");
            }
            return self.go_on(host, memory, pass);
        }
        let event = self.events.pop_front().flatten();
        let card = host.card_entry().map_or(99, |task| get(task + 0x80));
        let [state, kind] = window().map_or([0xffff; 2], |w| [get(w + 0x318), get(w + 0x640)]);
        if let Some((touch, [x, y])) = event.filter(|e| e.0 != MOVE && self.count >= 50) {
            say!(
                host,
                "portable.terms_fixture event kind={touch} x={x} y={y} frame={pass} card_entry_state={card} popup_wstate=0x{state:x} popup_wtype=0x{kind:x}"
            );
        }
        if let Some((DOWN, [x, y])) = event
            && trace.until == 0
            && window().is_some()
        {
            trace.arm(pass.wrapping_add(30));
            say!(host, "portable.touch_probe armed frame={pass} popup_wtype=0x{kind:x} at ({x},{y})");
        }
        match event {
            Some((touch, at)) => {
                host.touch(touch, at);
                self.count += 1;
            }
            None if pass >= trace.until => trace.until = 0,
            None => {}
        }
    }

    /// The touches so far are done: what the game shows decides on the next ones.
    fn go_on(&mut self, host: &Host, memory: Memory, pass: u32) {
        let get = |at: u64| memory.get::<u32>(at);
        let window: u64 = memory.get(WINDOWS + 0x90);
        let card = host.card_entry().map(|task| get(task + 0x80));
        let asked = (window != 0).then(|| get(window + 0x318));
        match (self.step, card) {
            (Step::Terms, _) => {
                /* "save with this card?": yes */
                if self.since.lasts(get(READER + 0x80) == 0xc, pass, 200) {
                    self.press(YES, 2);
                    self.enter(Step::Save);
                    say!(host, "portable.terms_fixture stage2 answer Yes at the registration confirmation frame={pass}");
                }
            }
            (_, None) => {}
            (Step::GenderAsked, Some(state)) if state != 6 => {
                let tries = self.tries;
                say!(host, "portable.terms_fixture stage3 done: CARD_ENTRY_MAIN left state 6 (now {state}) frame={pass} taps_on_confirm={tries}");
                self.enter(Step::Name);
                self.name(host, state, asked, pass);
            }
            (Step::Save | Step::Gender, Some(state)) => {
                if self.since.lasts(state == 6, pass, 200) {
                    self.press(MALE, 8);
                    self.step = Step::GenderAsked;
                    self.since.0 = None;
                    say!(host, "portable.terms_fixture stage3a tap the male button frame={pass}");
                }
            }
            (Step::GenderAsked, _) if self.tries < 3 => {
                if window == 0 {
                    self.window = None;
                    if self.tries > 0 && get(GENDER + 0x80) == 2 {
                        self.step = Step::Gender;
                        self.since.0 = None;
                        say!(host, "portable.terms_fixture stage3: popup closed back to the selection, tapping a gender again frame={pass}");
                    }
                } else if self.settled(get(window + 0x318), pass) {
                    self.press([LEFT, RIGHT, CENTRE][self.tries], [12, 40, 2][self.tries]);
                    self.answered(pass);
                    let (tries, state) = (self.tries, get(window + 0x318));
                    say!(host, "portable.terms_fixture stage3b tap the confirm button #{tries} frame={pass} popup_wstate=0x{state:x}");
                }
            }
            (Step::Name, Some(state)) => self.name(host, state, asked, pass),
            (Step::NameAsked, Some(8)) if self.tries < 3 => {
                if window == 0 {
                    self.window = None;
                } else if self.settled(get(window + 0x318), pass) && self.window == Some(0xc) {
                    let at = [RIGHT, LEFT, CENTRE][self.tries];
                    self.press(at, 12);
                    self.answered(pass);
                    let (tries, [x, y], kind) = (self.tries, at, get(window + 0x640));
                    say!(host, "portable.terms_fixture stage4b tap the name confirmation #{tries} at ({x},{y}) frame={pass} popup_wtype=0x{kind:x}");
                }
            }
            _ => {}
        }
    }
    fn enter(&mut self, step: Step) {
        (self.step, self.since, self.window, self.tries) = (step, Since(None), None, 0);
    }
    /// The player types a name with the game's own keyboard.
    fn name(&mut self, host: &Host, state: u32, asked: Option<u32>, pass: u32) {
        if !self.since.lasts(state == 8, pass, 300) {
            return;
        }
        for key in NAME {
            self.press(key, 2);
            self.wait(40);
        }
        self.press(DONE, 12);
        self.wait(60);
        self.enter(Step::NameAsked);
        if let Some(window) = asked {
            self.settled(window, pass);
        }
        say!(host, "portable.terms_fixture stage4 type the Master name and confirm frame={pass}");
    }
    /// Whether the window has been in this state for 150 passes.
    fn settled(&mut self, state: u32, pass: u32) -> bool {
        if self.window != Some(state) {
            self.window = Some(state);
            self.since.0 = Some(pass);
            return false;
        }
        self.since.lasts(true, pass, 150)
    }
    /// One more try is made; the next one waits for a while.
    fn answered(&mut self, pass: u32) {
        self.wait(250);
        self.tries += 1;
        self.since.0 = Some(pass.wrapping_add(1000));
    }

    /// The game's objects that take part in it, whenever one of them changes.
    fn report(&mut self, host: &Host, memory: Memory) {
        if self.lines >= 600 {
            return;
        }
        let get = |at: u64| memory.get::<u32>(at);
        let byte = |at: u64| u32::from(memory.get::<u8>(at));
        let (timer, name) = (IMAGE + 0x1c5_8700, IMAGE + 0x1c5_7bb0);
        let window: u64 = memory.get(WINDOWS + 0x90);
        let of = |o: u64| if window != 0 { get(window + o) } else { 0xffff };
        let buttons: u64 = if window != 0 { memory.get(window + 0x610) } else { 0 };
        let pressed = |i: u64| byte(buttons + 0x78 * i + 0x50) | byte(buttons + 0x78 * i + 0x51) << 8;
        let now = [
            get(WINDOWS + 0x80),
            (window != 0).into(),
            of(0x318),
            of(0x640),
            get(GENDER + 0x80),
            get(GENDER + 0x94),
            get(GENDER + 0x1320),
            get(timer + 0x80),
            get(timer + 0x84),
            get(timer + 0x88),
            byte(timer + 0x110),
            byte(timer + 0x111),
            get(name + 0x80),
            byte(GENDER + 0x690),
            byte(GENDER + 0x390),
            byte(WINDOWS + 0x9c),
            byte(IMAGE + 0x1f1_5ef2),
            if window != 0 { byte(window + 0x68b) } else { 0xff },
            of(0xe08),
            of(0xe10),
            of(0x628),
            if buttons != 0 { pressed(0) } else { 0xffff },
            if buttons != 0 && of(0x628) > 1 { pressed(1) } else { 0xffff },
            0,
        ];
        /* the countdown is another one in every pass */
        let mut steady = now;
        for i in [7, 8, 18] {
            steady[i] = 0;
        }
        if self.told.replace(steady) == Some(steady) {
            return;
        }
        self.lines += 1;
        let pass = host.passes();
        let [state, open, wstate, wtype, gender, chosen, cursor, t0, t1, t2, f0, f1, naming, a0, a1, m9c, wait, w68b, cd, res, n, b0, b1, _] = now;
        let (cd, res) = (cd as i32, res as i32);
        say!(
            host,
            "portable.confirm_probe frame={pass} mgr[state={state} win={open} wstate=0x{wstate:x} wtype=0x{wtype:x}] selgender[state={gender} chosen={chosen} cursor={cursor} anim={a0}/{a1}] timer[{t0} {t1} {t2} flags={f0}/{f1}] name_task[state={naming}] mgr9c={m9c} wait_flags=0x{wait:x} win68b={w68b} cd={cd} res={res} nbtn={n} btn0=0x{b0:x} btn1=0x{b1:x}"
        );
    }
}
