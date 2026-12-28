//! The unattended player of the test battles (contract: `src/guest/boot/executor/guest_player.h`; what each lesson of the
//! tutorial asks for is in `guest_player.inc`). It decides from what a player sees, and only presses.
use super::eh::machine::Cpu;
use crate::game_input::{key, pad};
use std::{
    ffi::{CString, c_char, c_void},
    fmt::Arguments,
};

const ATTACK: u32 = 0x08;
const TARGET: u32 = 0x14;
const PHANTASM: u32 = key::SPACE;
const DASH: u32 = 0xe1;
const DOWN: u32 = 1;
const MOVE: u32 = 2;
const UP: u32 = 3;
/// The first skill icon of the battle's display, read from an image of 1920x1080.
const SKILL: (u32, u32) = (803 * 65535 / 1919, 995 * 65535 / 1079);
/// Passes for which a direction is tried, and the first of them, in which the Servant turns.
const WINDOW: u32 = 14;
const SETTLE: u32 = 5;
/// Near enough to hit.
const REACH: f32 = 2.6;

/// `fgo_player_pass`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Pass {
    pass: u32,
    phase: u32,
    step: u32,
    distance: f32,
    dash: u32,
    left: u32,
    cleared: u32,
    timed_out: u32,
    lever: [i32; 2],
    presents: u64,
    battle: u32,
}
/// `fgo_player_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    key: unsafe extern "C" fn(*mut c_void, u32, u32),
    pad: unsafe extern "C" fn(*mut c_void, f32, f32, u32),
    touch: unsafe extern "C" fn(*mut c_void, u32, u32, u32),
    captures: unsafe extern "C" fn(u32, u32),
    now_ns: unsafe extern "C" fn() -> u64,
    actor: unsafe extern "C" fn(*mut c_void, *mut Cpu, *mut f32) -> u64,
    user: *mut c_void,
    passive: u32,
}
// SAFETY (all of them): `fgo_player_create`'s caller promises that the host's functions can be called.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn key(&self, code: u32, down: bool) {
        unsafe { (self.key)(self.user, code, down.into()) }
    }
    fn pad(&self, [x, y]: [f32; 2], buttons: u32) {
        unsafe { (self.pad)(self.user, x, y, buttons) }
    }
    fn touch(&self, kind: u32) {
        unsafe { (self.touch)(self.user, kind, SKILL.0, SKILL.1) }
    }
    fn captures(&self, stride: u32, burst: u32) {
        unsafe { (self.captures)(stride, burst) }
    }
    fn now(&self) -> u64 {
        unsafe { (self.now_ns)() }
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// One key, pressed or not.
struct Button {
    code: u32,
    down: bool,
}
impl Button {
    const fn new(code: u32) -> Self {
        Self { code, down: false }
    }
    /// Whether that changed it.
    fn set(&mut self, host: &Host, down: bool) -> bool {
        let changed = self.down != down;
        if changed {
            self.down = down;
            host.key(self.code, down);
        }
        changed
    }
}

/// The eight directions of the keyboard, clockwise from "forward": the keys (bits of `Steering::KEYS`) and their name.
const DIRECTIONS: [(u32, &str); 8] = [(1, "W"), (3, "W+D"), (2, "D"), (6, "S+D"), (4, "S"), (12, "S+A"), (8, "A"), (9, "W+A")];
const KEY_D: u32 = 2;
const KEY_A: u32 = 8;
#[derive(Clone, Copy, PartialEq)]
enum Heading {
    /// The four sides are tried, one after the other.
    Around(usize),
    /// Closing in.
    Straight,
    /// What is one step to the right, then to the left, of a direction that no longer helps.
    Right(usize),
    Left(usize),
}
/// Movement is relative to the game's camera, which follows the Servant: it tries directions and keeps the one that brings it
/// closer, as a player does.
struct Steering {
    held: u32,
    lines: u32,
    heading: Heading,
    direction: usize,
    /// When the present direction was taken; none before the first.
    since: Option<u32>,
    mark: f32,
    gain: [f32; 8],
    top: f32,
}
impl Steering {
    const KEYS: [u32; 4] = [key::W, key::D, key::S, key::A];
    fn hold(&mut self, host: &Host, keys: u32) {
        for (i, code) in Self::KEYS.into_iter().enumerate() {
            if (keys ^ self.held) & 1 << i != 0 {
                host.key(code, keys & 1 << i != 0);
            }
        }
        self.held = keys;
    }
    fn restart(&mut self) {
        self.heading = Heading::Around(0);
        self.since = None;
        self.gain = [0.0; 8];
        self.top = 0.0;
    }
    fn approach(&mut self, host: &Host, pass: u32, distance: f32) {
        let Some(since) = self.since else {
            self.since = Some(pass);
            self.direction = 0;
            return self.hold(host, DIRECTIONS[0].0);
        };
        let held = pass.wrapping_sub(since);
        if held == SETTLE {
            self.mark = distance;
        }
        if held < WINDOW {
            return;
        }
        let gain = self.mark - distance;
        self.gain[self.direction] = gain;
        self.since = Some(pass);
        if self.lines < 160 {
            self.lines += 1;
            let (name, passes, mark) = (DIRECTIONS[self.direction].1, WINDOW - SETTLE, self.mark);
            say!(host, "portable.battle_fixture keyboard: {name} for {passes} passes: distance {mark:.3} -> {distance:.3} ({:+.3})", -gain);
        }
        if !matches!(self.heading, Heading::Around(_)) && gain > self.top {
            self.top = gain;
        }
        (self.heading, self.direction) = match self.heading {
            Heading::Around(side @ 0..3) => (Heading::Around(side + 1), 2 * (side + 1)),
            Heading::Around(_) => {
                let (forward, right) = (self.gain[0] - self.gain[4], self.gain[2] - self.gain[6]);
                let bearing = right.atan2(forward);
                self.top = (forward * forward + right * right).sqrt() * 0.5;
                let direction = ((bearing / std::f32::consts::FRAC_PI_4).round() as i32).rem_euclid(8) as usize;
                let (degrees, name, pace) = (bearing * 57.29578, DIRECTIONS[direction].1, self.top);
                say!(
                    host,
                    "portable.battle_fixture keyboard: target bearing {degrees:.0} degrees clockwise from forward -> steer {name} (pace {pace:.3} per window)"
                );
                (Heading::Straight, direction)
            }
            Heading::Straight if gain >= 0.6 * self.top => return,
            Heading::Straight => (Heading::Right(self.direction), (self.direction + 1) % 8),
            Heading::Right(middle) => (Heading::Left(middle), (middle + 7) % 8),
            Heading::Left(middle) => {
                let best = [(middle + 1) % 8, (middle + 7) % 8].into_iter().fold(middle, |best, d| if self.gain[d] > self.gain[best] { d } else { best });
                if self.gain[best] < 0.25 * self.top { (Heading::Around(0), 0) } else { (Heading::Straight, best) }
            }
        };
        self.hold(host, DIRECTIONS[self.direction].0);
    }
}

/// How far the tutorial is.
#[derive(Clone, Copy, PartialEq, PartialOrd)]
enum Stage {
    Waiting,
    Move,
    Stopping,
    Stopped,
    StickRight,
    StickHalf,
    Dash,
    Dashed,
    Walk,
    Attack,
    Attacked,
    Target,
    Targeted,
    Guard,
    Guarded,
    Evade,
    Evaded,
    Skill,
    Skilled,
    Phantasm,
    Finished,
}
struct Lessons {
    stage: Stage,
    since: u32,
    announced: bool,
    attack: Button,
    target: Button,
    dash: Button,
    phantasm: Button,
    touching: bool,
    /// Where the Servant stood when something began.
    start: f32,
    /// The first key of lesson 1: its pass, the distance and the time; whether the Servant has moved since.
    first_key: Option<(u32, f32, u64)>,
    answered: bool,
    stick: usize,
    dash_best: u32,
    /// Since when the beat of the attacks, or a dash without progress, counts.
    mark: u32,
    attacks: u32,
    /// What the present lesson has pressed.
    presses: u32,
    left_seen: u32,
    to_right: bool,
}
const STICK: [[f32; 2]; 4] = [[0.0, 1.0], [1.0, 0.0], [0.0, -1.0], [-1.0, 0.0]];

impl Lessons {
    fn enter(&mut self, stage: Stage, pass: u32) {
        self.stage = stage;
        self.since = pass;
        self.presses = 0;
    }
    fn lead(&mut self, host: &Host, steering: &mut Steering, at: &Pass) {
        let Pass { pass, distance, left, cleared, timed_out, presents, .. } = *at;
        if !self.announced {
            self.announced = true;
            say!(
                host,
                "portable.battle_fixture armed (TEST ONLY): lessons 1, 3, 4, 5, 6 and 8 on the keyboard path, lesson 2 on the controlled gamepad backend, lesson 7 on the pointer (touch) path; no guest writes"
            );
        }
        let lesson = if at.phase == 3 { at.step } else { u32::MAX };
        let ended = format!("ended by the game: cleared={cleared} timed_out={timed_out};");

        /* lesson 1: move, on the keyboard */
        if lesson == 1 {
            if self.stage == Stage::Waiting {
                self.enter(Stage::Move, pass);
                steering.restart();
                return say!(host, "portable.battle_fixture lesson 1 (move) is running: distance to the target {distance:.3} pass={pass}");
            }
            if pass.wrapping_sub(self.since) < 30 {
                return;
            }
            match self.first_key {
                None => {
                    self.first_key = Some((pass, distance, host.now()));
                    host.captures(20, 161);
                    say!(host, "portable.battle_fixture private captures of lesson 1 start at present {}", presents + 1);
                }
                Some((first, from, then)) if !self.answered && (distance - from > 0.004 || from - distance > 0.004) => {
                    self.answered = true;
                    let (passes, ms) = (pass.wrapping_sub(first), host.now().wrapping_sub(then) as f64 / 1e6);
                    say!(
                        host,
                        "portable.battle_fixture keyboard: the Servant started to move {passes} passes ({ms:.1} ms) after the first key message was posted"
                    );
                }
                _ => {}
            }
            return steering.approach(host, pass, distance);
        }
        if self.stage == Stage::Move {
            self.enter(Stage::Stopping, pass);
            self.start = distance;
            steering.hold(host, 0);
            say!(host, "portable.battle_fixture lesson 1 {ended} all keys released at distance {distance:.3} pass={pass}");
        }
        if self.stage == Stage::Stopping {
            match pass.wrapping_sub(self.since) {
                25 => self.start = distance,
                55 => {
                    self.stage = Stage::Stopped;
                    let start = self.start;
                    let still = if start - distance < 0.02 && distance - start < 0.02 { "stands still" } else { "is still moving" };
                    say!(
                        host,
                        "portable.battle_fixture keyboard: keys released; between 25 and 55 passes later the distance went {start:.3} -> {distance:.3}: the Servant {still}"
                    );
                }
                _ => {}
            }
        }

        /* lesson 2: dash, on the gamepad */
        if lesson == 3 {
            return self.lesson_dash(host, at);
        }
        if (Stage::StickRight..=Stage::Dash).contains(&self.stage) {
            self.stage = Stage::Dashed;
            host.pad([0.0; 2], 0);
            say!(host, "portable.battle_fixture lesson 2 {ended} gamepad released pass={pass}");
        }

        /* lesson 3: walk into range, then the attack key: held for 4 passes, released for 14 */
        if lesson == 5 {
            if self.stage < Stage::Walk {
                self.enter(Stage::Walk, pass);
                steering.restart();
                self.mark = pass;
                self.attacks = 0;
                return say!(host, "portable.battle_fixture lesson 3 (attack) is running: distance to the target {distance:.3} pass={pass}");
            }
            if pass.wrapping_sub(self.since) < 30 {
                return;
            }
            if self.stage == Stage::Walk {
                if distance > REACH {
                    return steering.approach(host, pass, distance);
                }
                self.stage = Stage::Attack;
                steering.hold(host, 0);
                self.mark = pass;
                return say!(host, "portable.battle_fixture keyboard: in range at distance {distance:.3}, movement keys released pass={pass}");
            }
            if distance > 3.6 {
                self.attack.set(host, false);
                self.stage = Stage::Walk;
                return steering.restart();
            }
            match pass.wrapping_sub(self.mark) % 18 {
                0 => {
                    if self.attack.set(host, true) {
                        self.attacks += 1;
                        if self.attacks <= 12 {
                            say!(host, "portable.battle_fixture keyboard: attack key press #{} distance={distance:.3} pass={pass}", self.attacks);
                        }
                    }
                }
                4 => _ = self.attack.set(host, false),
                _ => {}
            }
            return;
        }
        if matches!(self.stage, Stage::Walk | Stage::Attack) {
            self.stage = Stage::Attacked;
            steering.hold(host, 0);
            self.attack.set(host, false);
            say!(host, "portable.battle_fixture lesson 3 {ended} {} attack presses; keys released pass={pass}", self.attacks);
        }

        /* lesson 4: another target, by a short press of its key, once a second */
        if lesson == 7 {
            if self.stage < Stage::Target {
                self.enter(Stage::Target, pass);
                self.target.down = false;
                return say!(host, "portable.battle_fixture lesson 4 (switch target) is running pass={pass}");
            }
            match pass.wrapping_sub(self.since) % 60 {
                30 if self.target.set(host, true) => {
                    self.presses += 1;
                    if self.presses <= 8 {
                        say!(host, "portable.battle_fixture keyboard: target key press #{} pass={pass}", self.presses);
                    }
                }
                34 => _ = self.target.set(host, false),
                _ => {}
            }
            return;
        }
        if self.stage == Stage::Target {
            self.stage = Stage::Targeted;
            self.target.set(host, false);
            say!(host, "portable.battle_fixture lesson 4 {ended} {} target key presses pass={pass}", self.presses);
        }

        /* lesson 5: guard, by the attack key against the enemy's attack: 3 passes down, 5 up */
        if lesson == 8 {
            if self.stage < Stage::Guard {
                self.enter(Stage::Guard, pass);
                self.left_seen = left;
                self.attack.set(host, false);
                return say!(host, "portable.battle_fixture lesson 5 (guard) is running: the game asks for {left} guards pass={pass}");
            }
            if std::mem::replace(&mut self.left_seen, left) != left {
                let presses = self.presses;
                say!(host, "portable.battle_fixture keyboard: the game now asks for {left} more guard(s) after {presses} attack key presses pass={pass}");
            }
            match pass.wrapping_sub(self.since) % 8 {
                0 => self.presses += u32::from(self.attack.set(host, true)),
                3 => _ = self.attack.set(host, false),
                _ => {}
            }
            return;
        }
        if self.stage == Stage::Guard {
            self.stage = Stage::Guarded;
            self.attack.set(host, false);
            say!(host, "portable.battle_fixture lesson 5 {ended} {} attack key presses pass={pass}", self.presses);
        }

        /* lesson 6: evade: the dash key, shortly, while the lever is held to the left and to the right in turn */
        if lesson == 10 {
            if self.stage < Stage::Evade {
                self.enter(Stage::Evade, pass);
                self.to_right = false;
                self.left_seen = left;
                self.dash.down = false;
                steering.hold(host, 0);
                return say!(host, "portable.battle_fixture lesson 6 (evade) is running: the game asks for {left} evasions pass={pass}");
            }
            if std::mem::replace(&mut self.left_seen, left) != left {
                let presses = self.presses;
                say!(host, "portable.battle_fixture keyboard: the game now asks for {left} more evasion(s) after {presses} dash key presses pass={pass}");
            }
            match pass.wrapping_sub(self.since) % 75 {
                20 => steering.hold(host, if self.to_right { KEY_D } else { KEY_A }),
                26 if self.dash.set(host, true) => {
                    self.presses += 1;
                    if self.presses <= 12 {
                        let side = if self.to_right { "D" } else { "A" };
                        say!(host, "portable.battle_fixture keyboard: {side} held, dash key press #{} pass={pass}", self.presses);
                    }
                }
                30 => _ = self.dash.set(host, false),
                45 => {
                    steering.hold(host, 0);
                    self.to_right = !self.to_right;
                }
                _ => {}
            }
            return;
        }
        if self.stage == Stage::Evade {
            self.stage = Stage::Evaded;
            steering.hold(host, 0);
            self.dash.set(host, false);
            say!(host, "portable.battle_fixture lesson 6 {ended} {} dash key presses pass={pass}", self.presses);
        }

        /* lesson 7: a skill, by a touch */
        if lesson == 11 {
            if self.stage < Stage::Skill {
                self.enter(Stage::Skill, pass);
                self.touching = false;
                return say!(host, "portable.battle_fixture lesson 7 (skill) is running pass={pass}");
            }
            match (pass.wrapping_sub(self.since) % 90, self.touching) {
                (30, false) => {
                    host.touch(DOWN);
                    self.touching = true;
                    self.presses += 1;
                    if self.presses <= 6 {
                        say!(host, "portable.battle_fixture pointer: tap #{} on the first skill icon pass={pass}", self.presses);
                    }
                }
                (31..35, true) => host.touch(MOVE),
                (35, true) => {
                    host.touch(UP);
                    self.touching = false;
                }
                _ => {}
            }
            return;
        }
        if self.stage == Stage::Skill {
            self.stage = Stage::Skilled;
            if std::mem::take(&mut self.touching) {
                host.touch(UP);
            }
            say!(host, "portable.battle_fixture lesson 7 {ended} {} taps pass={pass}", self.presses);
        }

        /* lesson 8: the Noble Phantasm, by a long press */
        if lesson == 12 {
            if self.stage < Stage::Phantasm {
                self.enter(Stage::Phantasm, pass);
                self.phantasm.down = false;
                return say!(host, "portable.battle_fixture lesson 8 (Noble Phantasm) is running pass={pass}");
            }
            match pass.wrapping_sub(self.since) % 480 {
                30 if self.phantasm.set(host, true) => {
                    self.presses += 1;
                    if self.presses <= 6 {
                        say!(host, "portable.battle_fixture keyboard: Noble Phantasm key held, press #{} pass={pass}", self.presses);
                    }
                }
                450 => _ = self.phantasm.set(host, false),
                _ => {}
            }
            return;
        }
        if self.stage == Stage::Phantasm {
            self.stage = Stage::Finished;
            self.phantasm.set(host, false);
            say!(host, "portable.battle_fixture lesson 8 {ended} {} Noble Phantasm key presses pass={pass}", self.presses);
        }
    }
    fn lesson_dash(&mut self, host: &Host, at: &Pass) {
        let Pass { pass, distance, presents, .. } = *at;
        if self.stage < Stage::StickRight {
            self.enter(Stage::StickRight, pass);
            self.stick = 0;
            self.dash_best = 0;
            self.mark = pass;
            host.pad([0.0; 2], 0);
            return say!(host, "portable.battle_fixture lesson 2 (dash) is running: controlled gamepad connected, stick centred pass={pass}");
        }
        let since = pass.wrapping_sub(self.since);
        match self.stage {
            /* which way is "right": the captured images of these passes show it */
            Stage::StickRight if since == 30 => {
                host.pad([1.0, 0.0], 0);
                host.captures(4, 33);
                say!(host, "portable.battle_fixture gamepad: left stick fully RIGHT, no button pass={pass} present={presents}");
            }
            Stage::StickRight if since == 75 => {
                host.pad([0.0; 2], 0);
                say!(host, "portable.battle_fixture gamepad: stick centred pass={pass} present={presents}");
            }
            Stage::StickRight if since >= 105 => {
                self.enter(Stage::StickHalf, pass);
                self.start = distance;
                host.pad([0.0, 0.55], 0);
                say!(host, "portable.battle_fixture gamepad: left stick at 55 % forward, no button (analog check) pass={pass}");
            }
            Stage::StickHalf if since >= 30 => {
                let (start, [x, y], stick) = (self.start, at.lever, self.stick);
                say!(
                    host,
                    "portable.battle_fixture gamepad: 55 % deflection for 30 passes: distance {start:.3} -> {distance:.3}; the game's slot holds lever=({x},{y})"
                );
                self.enter(Stage::Dash, pass);
                self.mark = pass;
                host.pad(STICK[stick], pad::A);
                say!(host, "portable.battle_fixture gamepad: full left stick + A (dash) direction {stick} pass={pass}");
            }
            Stage::Dash => {
                if at.dash > self.dash_best {
                    self.dash_best = at.dash;
                    if at.dash.is_multiple_of(30) {
                        say!(host, "portable.battle_fixture gamepad: the game's dash counter is at {} of 180 passes", at.dash);
                    }
                }
                /* the game counts passes without a pause; where an obstacle prevents that, the next direction */
                if at.dash != 0 {
                    self.mark = pass;
                } else if pass.wrapping_sub(self.mark) >= 150 {
                    self.stick = (self.stick + 1) % 4;
                    self.mark = pass;
                    self.dash_best = 0;
                    host.pad(STICK[self.stick], pad::A);
                    say!(host, "portable.battle_fixture gamepad: no dash progress, direction {} pass={pass}", self.stick);
                }
            }
            _ => {}
        }
    }
}

/// A real battle. Out of range it steers, in range it taps the attack key; another target when the present one cannot be
/// reached; every 30 seconds the Noble Phantasm key, held for 7.
struct Battle {
    since: Option<u32>,
    attack: Button,
    target: Button,
    phantasm: Button,
    beat: u32,
    target_at: u32,
    progress_at: u32,
    attacks: u32,
    targets: u32,
    phantasms: u32,
    lines: u32,
    best: f32,
}
impl Battle {
    /// # Safety
    /// `cpu` is what the host's `actor` takes.
    unsafe fn lead(&mut self, host: &Host, steering: &mut Steering, cpu: *mut Cpu, at: &Pass) {
        let pass = at.pass;
        if at.battle == 0 {
            if self.since.take().is_some() {
                steering.hold(host, 0);
                for button in [&mut self.attack, &mut self.target, &mut self.phantasm] {
                    button.set(host, false);
                }
                let Self { attacks, targets, phantasms, .. } = *self;
                say!(
                    host,
                    "portable.sortie_battle_fixture the battle mode ended: {attacks} attack taps, {targets} target switches, {phantasms} Noble Phantasm holds; all keys released pass={pass}"
                );
            }
            return;
        }
        let since = *self.since.get_or_insert_with(|| {
            steering.restart();
            self.best = 1e9;
            self.progress_at = pass;
            self.target_at = 0;
            say!(
                host,
                "portable.sortie_battle_fixture armed (TEST ONLY): real battle, keyboard path (W A S D, E attack, Q target, Space Noble Phantasm); reads the player's actor, writes nothing pass={pass}"
            );
            pass
        });
        let running = pass.wrapping_sub(since);
        /* the opening banner and voice play first */
        if running < 300 {
            return;
        }
        let mut distance = -1.0;
        // SAFETY: the caller's promise.
        let actor = unsafe { (host.actor)(host.user, cpu, &mut distance) };
        let usable = actor != 0 && distance > 0.0 && distance < 200.0;
        if self.lines < 400 && running.is_multiple_of(300) {
            self.lines += 1;
            let Self { attacks, targets, .. } = *self;
            say!(host, "portable.sortie_battle_fixture pass={pass} actor={actor:x} distance={distance:.3} attack taps={attacks} target switches={targets}");
        }
        let targeted = pass.wrapping_sub(self.target_at);
        if self.target.down {
            if targeted >= 3 {
                self.target.set(host, false);
            }
            return;
        }
        let passive = host.passive != 0;
        if !passive && running % 1800 >= 1500 {
            if !self.phantasm.down {
                steering.hold(host, 0);
                self.attack.set(host, false);
                self.phantasms += 1;
                self.phantasm.set(host, true);
            }
            return;
        }
        self.phantasm.set(host, false);
        if usable && distance < self.best - 0.05 {
            self.best = distance;
            self.progress_at = pass;
        }
        if !usable || pass.wrapping_sub(self.progress_at) > 600 {
            if targeted >= 90 {
                steering.hold(host, 0);
                self.target_at = pass;
                self.targets += 1;
                self.target.set(host, true);
                self.best = 1e9;
                self.progress_at = pass;
                steering.restart();
            }
            return;
        }
        if distance > REACH {
            self.attack.set(host, false);
            return steering.approach(host, pass, distance);
        }
        steering.hold(host, 0);
        if passive {
            return;
        }
        self.progress_at = pass;
        self.best = distance;
        let beat = self.beat % 12;
        self.beat = self.beat.wrapping_add(1);
        match beat {
            0 => self.attacks += u32::from(self.attack.set(host, true)),
            4 => _ = self.attack.set(host, false),
            _ => {}
        }
    }
}

/// `fgo_player`
pub struct Player {
    host: Host,
    steering: Steering,
    lessons: Lessons,
    battle: Battle,
}

mod exports {
    use super::*;

    /// # Safety
    /// The host's functions are what `guest_player.h` says, until `fgo_player_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_player_create(host: *const Host) -> *mut Player {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Player {
            host,
            steering: Steering { held: 0, lines: 0, heading: Heading::Around(0), direction: 0, since: None, mark: 0.0, gain: [0.0; 8], top: 0.0 },
            lessons: Lessons {
                stage: Stage::Waiting,
                since: 0,
                announced: false,
                attack: Button::new(ATTACK),
                target: Button::new(TARGET),
                dash: Button::new(DASH),
                phantasm: Button::new(PHANTASM),
                touching: false,
                start: 0.0,
                first_key: None,
                answered: false,
                stick: 0,
                dash_best: 0,
                mark: 0,
                attacks: 0,
                presses: 0,
                left_seen: 0,
                to_right: false,
            },
            battle: Battle {
                since: None,
                attack: Button::new(ATTACK),
                target: Button::new(TARGET),
                phantasm: Button::new(PHANTASM),
                beat: 0,
                target_at: 0,
                progress_at: 0,
                attacks: 0,
                targets: 0,
                phantasms: 0,
                lines: 0,
                best: 0.0,
            },
        }))
    }
    /// # Safety
    /// `player` is from `fgo_player_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_player_destroy(player: *mut Player) {
        if !player.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(player) });
        }
    }
    /// # Safety
    /// `player` is from `fgo_player_create`, used by one thread; `cpu` is that thread's state.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_player_step(player: *mut Player, cpu: *mut Cpu, at: *const Pass) {
        // SAFETY: the caller's.
        unsafe {
            let (Player { host, steering, lessons, battle }, at) = (&mut *player, *at);
            lessons.lead(host, steering, &at);
            battle.lead(host, steering, cpu, &at);
        }
    }
}
