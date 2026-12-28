//! What the log tells about the game's own screens and start (contract: `src/guest/boot/executor/guest_watch.h`; how each of
//! the game's objects was understood is in `guest_watch.inc`). It only looks.
//!
//! Some of the functions are entered by several threads of the game, so everything that is kept is atomic. Nothing is borrowed
//! over a call into the game.
use super::eh::machine::{Cpu, Machine, R8, RCX, RDX};
use std::{
    ffi::{CString, c_char},
    fmt::Arguments,
    sync::{
        Mutex, PoisonError,
        atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering::Relaxed},
    },
};

const CHECKS: usize = 9;
const TRANSITIONS: usize = 16;

/// `fgo_watch_facts`
#[repr(C)]
#[derive(Default)]
pub struct Facts {
    startup_observed: AtomicU32,
    startup_state: AtomicU32,
    check_armed: [AtomicU32; CHECKS],
    check_state: [AtomicU32; CHECKS],
    check_result: [AtomicU32; CHECKS],
    startup_countdown: AtomicU32,
    startup_armed_at: AtomicU32,
    check_second: [AtomicU32; CHECKS],
    data_observed: AtomicU32,
    data_state: AtomicU32,
    data_flags18: AtomicU32,
    data_flags1c: AtomicU32,
    pending_observed: AtomicU32,
    pending_handle: AtomicU32,
    pending_flags: AtomicU32,
    transition_count: AtomicU32,
    /// From main and sub, to main and sub, in which pass.
    transitions: [[AtomicU32; 5]; TRANSITIONS],
    mode_observed: AtomicU32,
    mode_main: AtomicU32,
    mode_sub: AtomicU32,
    mode_main_phase: AtomicU32,
    mode_sub_phase: AtomicU32,
    app_errors: AtomicU32,
    app_error_number: AtomicU32,
    app_error_pass: AtomicU32,
    errors: AtomicU32,
    error_number: AtomicU32,
    error_sub_number: AtomicU32,
    error_pass: AtomicU32,
    error_site: AtomicU32,
    exit_observed: AtomicU32,
    exit_completion: AtomicU32,
    exit_change_requested: AtomicU32,
    exit_requested_main: AtomicU32,
    exit_pass: AtomicU32,
    lfs_observed: AtomicU32,
    lfs_state: AtomicU32,
    lfs_result: AtomicU32,
    lfs_server: AtomicU32,
    lfs_updates: AtomicU32,
    lfs_finished: AtomicU32,
    lfs_client_state: AtomicU32,
    lfs_client_result: AtomicU32,
    lfs_client_connected: AtomicU32,
    credit_observed: AtomicU32,
    credit_free_play: AtomicU32,
    credit_coins: AtomicU32,
    credit_caller: AtomicU32,
    credit_exit_observed: AtomicU32,
    credit_exit_free_play: AtomicU32,
    credit_exit_coins: AtomicU32,
    error_920: AtomicU32,
    error_949: AtomicU32,
    milestones: AtomicU32,
    data_entered: AtomicU32,
    adv_cmn_requested: AtomicU32,
    adv_cmn_ready: AtomicU32,
    advertise: AtomicU32,
    adv_logo: AtomicU32,
    title_request: AtomicU32,
    selector: AtomicU32,
    deck_resolutions: AtomicU32,
    deck_servants: AtomicU32,
    deck_equips: AtomicU32,
    /// A signed number.
    deck_result: AtomicU32,
}
/// `fgo_watch_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    entered: unsafe extern "C" fn(u32) -> u32,
    read: unsafe extern "C" fn(u64, *mut u8, u32) -> u32,
    call: unsafe extern "C" fn(*mut Cpu, u64, *const u64, u32) -> u64,
    frames: unsafe extern "C" fn(*mut Cpu, *mut u32, u32) -> u32,
    scene: unsafe extern "C" fn(u32, u32),
    resources: unsafe extern "C" fn(),
    facts: *const Facts,
    portable: u32,
    arcade: u32,
}

/// What something was last seen with, and how many lines it has had.
struct Topic<const N: usize> {
    last: [AtomicU32; N],
    lines: AtomicU32,
}
impl<const N: usize> Default for Topic<N> {
    fn default() -> Self {
        Self { last: [const { AtomicU32::new(u32::MAX) }; N], lines: AtomicU32::new(0) }
    }
}
impl<const N: usize> Topic<N> {
    /// What it was, and whether to log that it is another one now.
    fn turn(&self, now: [u32; N], limit: u32) -> ([u32; N], bool) {
        let old = std::array::from_fn(|i| self.last[i].swap(now[i], Relaxed));
        (old, old != now && few(&self.lines, limit))
    }
}
/// Counts one more, up to `limit`; whether it did.
fn few(lines: &AtomicU32, limit: u32) -> bool {
    lines.try_update(Relaxed, Relaxed, |n| (n < limit).then_some(n + 1)).is_ok()
}
fn get(fact: &AtomicU32) -> u32 {
    fact.load(Relaxed)
}
fn set(fact: &AtomicU32, value: u32) {
    fact.store(value, Relaxed)
}
/// Whether it was another value before.
fn change(fact: &AtomicU32, value: u32) -> bool {
    fact.swap(value, Relaxed) != value
}

/// `fgo_watch`
pub struct Watch {
    host: Host,
    /// The game's mode manager.
    control: AtomicU64,
    /// The game's shutdown has begun, and the steps of it that were seen.
    shutdown: AtomicBool,
    steps: AtomicU32,
    card_read: Topic<2>,
    selector: Topic<1>,
    gp_window: Topic<1>,
    deck_manager: Topic<2>,
    card_entry: Topic<1>,
    sortie: Topic<1>,
    burst: Topic<1>,
    menu: Topic<3>,
    streams: AtomicU32,
    voices: AtomicU32,
    effects: AtomicU32,
    deck_reads: AtomicU32,
    grants: AtomicU32,
    credits: AtomicU32,
    draw_lists: AtomicU32,
    /// The requests to the title server by their name, and how often each was logged.
    requests: Mutex<Vec<(Vec<u8>, u32)>>,
}
// SAFETY: the host's functions may be called from any thread that runs the game's code, and its facts are atomic.
unsafe impl Send for Watch {}
// SAFETY: likewise.
unsafe impl Sync for Watch {}

const IMAGE: u64 = 0x1_4000_0000;
const IMAGE_BYTES: u64 = 0x203_9000;
const fn image(at: u64) -> u64 {
    IMAGE + at
}
/// Where in the image this is; an address outside of it stays what it is.
fn in_image(address: u64) -> u64 {
    if (IMAGE..IMAGE + IMAGE_BYTES).contains(&address) { address - IMAGE } else { address }
}
/// The game's registry of named resources, and its graphics object.
const REGISTRY: u64 = image(0x1c1_5b80);
const GRAPHICS: u64 = image(0x1cb_0220);
/// Its manager of spent credits.
const CREDIT_MANAGER: u64 = image(0x1c9_0c60);
const MAIN_LOOP: u32 = 0x27_9f50;
const SHUTDOWN: u32 = 0x27_a360;
/// The functions that the game's shutdown calls, in its order.
const STEPS: [u32; 29] = [
    0x69_dbb0, 0xb9_5ec0, 0x2f_d100, 0xaf_cce0, 0x28_44d0, 0x9c_fc50, 0xa6_2420, 0x3c_3340, 0x9e_4530, 0xd4_b010, 0xa8_6c60, 0xb4_a490, 0xa0_c320, 0x68_f960,
    0x9d_0890, 0xdc_c540, 0xab_5330, 0x25_d860, 0xd2_f0f0, 0xbf_7460, 0x25_9d00, 0x9d_1ea0, 0x28_3370, 0x6a_80d0, 0x28_0040, 0x26_92a0, 0xbf_81e0, 0xbf_7eb0,
    0x28_69b0,
];

/// The game is about to enter a function: its thread's registers, and the memory.
#[derive(Clone, Copy)]
struct Look<'a> {
    watch: &'a Watch,
    facts: &'a Facts,
    m: Machine,
}
macro_rules! say {
    ($to:expr, $($text:tt)*) => { $to.log(format_args!($($text)*)) };
}
impl Look<'_> {
    fn log(self, text: Arguments) {
        self.log_bytes(&[text.to_string().as_bytes()])
    }
    /// A line with text of the game's in it, whatever that holds.
    fn log_bytes(self, parts: &[&[u8]]) {
        let text = CString::new(parts.concat()).unwrap_or_default();
        // SAFETY: the promise of `fgo_watch_create`, here and for the host's other functions below.
        unsafe { (self.watch.host.log)(text.as_ptr()) }
    }
    /// How often a function was entered before.
    fn entered(self, function: u32) -> u32 {
        // SAFETY: see `log_bytes`.
        unsafe { (self.watch.host.entered)(function) }
    }
    fn pass(self) -> u32 {
        self.entered(MAIN_LOOP)
    }
    fn get8(self, at: u64) -> u32 {
        self.m.memory.get::<u8>(at).into()
    }
    fn get32(self, at: u64) -> u32 {
        self.m.memory.get(at)
    }
    fn get64(self, at: u64) -> u64 {
        self.m.memory.get(at)
    }
    /// The function's first argument: mostly the object that it belongs to.
    fn this(self) -> u64 {
        self.m.general(RCX)
    }
    fn caller(self) -> u64 {
        in_image(self.get64(self.m.stack()))
    }
    fn call(self, function: u64, arguments: &[u64]) -> u64 {
        // SAFETY: see `log_bytes`; the host reads `arguments` before the call.
        unsafe { (self.watch.host.call)(self.m.cpu(), function, arguments.as_ptr(), arguments.len() as u32) }
    }
    /// Of any address: none if it leads nowhere.
    fn try_read<const N: usize>(self, at: u64) -> Option<[u8; N]> {
        let mut bytes = [0; N];
        let readable = at != 0
            && bytes.chunks_mut(16).enumerate().all(|(i, part)| {
                // SAFETY: see `log_bytes`; it writes at most that many bytes.
                unsafe { (self.watch.host.read)(at.wrapping_add(16 * i as u64), part.as_mut_ptr(), part.len() as u32) != 0 }
            });
        readable.then_some(bytes)
    }
    fn words<const N: usize>(self, at: u64) -> Option<[u64; N]> {
        let mut words = [0; N];
        for (i, word) in words.iter_mut().enumerate() {
            *word = u64::from_le_bytes(self.try_read(at.wrapping_add(8 * i as u64))?);
        }
        Some(words)
    }
    /// A text up to its 0, or as far as it can be read: at most 96 bytes.
    fn text(self, at: u64) -> Vec<u8> {
        let mut text = Vec::new();
        for part in 0..6 {
            let Some(bytes) = self.try_read::<16>(at.wrapping_add(16 * part)) else { break };
            let end = bytes.iter().position(|c| *c == 0);
            text.extend_from_slice(&bytes[..end.unwrap_or(16)]);
            if end.is_some() {
                break;
            }
        }
        text
    }
    /// A `std::string` of the game's.
    fn string(self, object: u64) -> Vec<u8> {
        let Some([first, second, _, room]) = self.words::<4>(object) else { return Vec::new() };
        if room > 0xf {
            return self.text(first);
        }
        let inline = [first.to_le_bytes(), second.to_le_bytes()].concat();
        inline[..15].iter().copied().take_while(|c| *c != 0).collect()
    }

    /// Of the PC profile.
    fn screens(self, function: u32, main: bool) -> bool {
        let (watch, facts) = (self.watch, self.facts);
        match function {
            0xaa_c4f0 | 0xaa_c2f0 => set(&facts.data_entered, 1),
            0xaa_4900 => {
                set(&facts.advertise, 1);
                if get(&facts.adv_cmn_requested) != 0 && self.get32(image(0x1c8_1e58)) >= 2 {
                    if change(&facts.adv_cmn_ready, 1) {
                        say!(self, "portable.adv_cmn.ready original Advertise initialization passed17b340");
                    }
                    facts.milestones.fetch_or(32, Relaxed);
                }
            }
            0x17_c060 => {
                let range = self.m.general(RDX);
                let (begin, end) = (self.get64(range), self.get64(range + 8));
                if end.checked_sub(begin) == Some(7) && (begin..end).map(|at| self.m.memory.get::<u8>(at)).eq(*b"ADV_CMN") {
                    set(&facts.adv_cmn_requested, 1);
                    say!(self, "portable.adv_cmn.requested original descriptor ADV_CMN");
                }
            }
            0xd3_7330 | 0xd3_2e40 | 0xd3_27e0 => self.sound(function),
            0xaa_4650 => set(&facts.adv_logo, 1),
            0xaa_bdb0 => set(&facts.selector, 1),
            0xaf_3790 | 0xb1_6990 => set(&facts.title_request, 1),
            0x88_d660 => {
                if main {
                    let now = self.get32(self.this() + 0x20);
                    if let ([last], true) = watch.selector.turn([now], 64) {
                        say!(self, "portable.selector state {last}->{now} pass={}", self.pass());
                    }
                }
                set(&facts.selector, 1);
            }
            SHUTDOWN if main => {
                let begins = !watch.shutdown.swap(true, Relaxed);
                if begins {
                    say!(self, "portable.shutdown sequence 0x27a360 entered pass={}", self.pass());
                }
                return begins;
            }
            _ => {
                if main {
                    self.main_screens(function);
                }
                if function == 0x28_69b0 {
                    self.registry();
                }
            }
        }
        false
    }
    fn main_screens(self, function: u32) {
        let (watch, this) = (self.watch, self.this());
        match function {
            0x88_7880 => {
                let (state, result) = (self.get32(this + 0x80), self.get32(this + 0xb8));
                if let ([last, _], true) = watch.card_read.turn([state, result], 96) {
                    let (mode, adapter, pass) = (self.get32(this + 0xbc), self.get8(this + 0xfc), self.pass());
                    say!(self, "portable.card_read state {last}->{state} result={result} mode={mode} adapter={adapter} pass={pass}");
                }
            }
            0x87_9c10 => {
                let state = self.get32(this + 0x80);
                if let ([last], true) = watch.gp_window.turn([state], 64) {
                    let (free, mode, bought) = (self.get8(this + 0x98), self.get32(this + 0x90), self.get8(this + 0x84));
                    let [a, b, c, option] = [0x2e0, 0x2e4, 0x2e8, 0x300].map(|at| self.get32(this + at));
                    say!(
                        self,
                        "portable.gp_window state {last}->{state} free_play={free} mode={mode} bought={bought} offers={a}/{b}/{c} option={} pass={}",
                        option as i32,
                        self.pass()
                    );
                }
            }
            0xdd_a690 => self.deck_manager(this),
            0xdd_a3a0 => self.deck_resolved(),
            0x28_4960 => self.title_request(),
            0xdd_afc0 if few(&watch.deck_reads, 16) => {
                say!(self, "portable.deck_manager read requested by the game (caller {:x}) pass={}", self.caller() as u32, self.pass())
            }
            0x7d_4610 if few(&watch.grants, 16) => {
                let [gp, bonus, credits] = [0, 4, 8].map(|at| self.get32(self.m.general(RDX) + at));
                let (before, pass) = (self.get32(this + 0x88), self.pass());
                say!(self, "portable.gp_grant by the original GP window: GP={gp} bonus={bonus} credits={credits} total before={before} pass={pass}");
            }
            0xb1_0d40 | 0xb0_65f0 | 0xb0_3590 if this == CREDIT_MANAGER && few(&watch.credits, 24) => {
                let step = match function {
                    0xb0_3590 => "start",
                    0xb1_0d40 => "result handler",
                    _ => "completion",
                };
                let (sent, answer, pass) = (self.get8(this + 0x88), self.get32(this + 0xa8), self.pass());
                say!(self, "portable.spend_credit {step}: sent={sent} answer code={answer} pass={pass}");
            }
            0x88_b8b0 => {
                let state = self.get32(this + 0x80);
                if let ([last], true) = watch.card_entry.turn([state], 64) {
                    say!(self, "portable.card_entry state {last}->{state} pass={}", self.pass());
                }
            }
            0x8a_2f50 => {
                let now = self.get32(this + 0x4210) | self.get8(this + 0xbb4c) << 16;
                if watch.sortie.turn([now], 64).1 {
                    say!(self, "portable.sortie state {} failed={} pass={}", now & 0xffff, now >> 16, self.pass());
                }
            }
            0x9c_d320 if few(&watch.draw_lists, 8) => {
                say!(self, "portable.sortie.card_draw_list requested (0x9cd320, caller {:x}) pass={}", self.caller() as u32, self.pass())
            }
            0xaa_9a60 => self.menu(),
            _ => self.shutdown_step(function),
        }
    }
    fn deck_manager(self, this: u64) {
        let result = self.get64(this + 0xf0);
        let state = self.get32(this + 0x80);
        let code = if result == 0 { 0 } else { self.get32(result) };
        if let ([last, _], true) = self.watch.deck_manager.turn([state, code], 96) {
            let (mut cards, mut unknown, mut flags) = (0, 0, [0; 4]);
            if result != 0 {
                (cards, unknown) = (self.get64(result + 0x10), self.get64(result + 0x20));
                flags = [0x28, 0x29, 0x2a, 0x2b].map(|at| self.get8(result + at));
            }
            let ([many, bad, other, odd], go) = (flags, self.get8(this + 0x8c));
            say!(
                self,
                "portable.deck_manager state {last}->{state} result={} go={go} cards={cards} unknown={unknown} flags[too many,bad entry,other kind,unknown]={many},{bad},{other},{odd} pass={}",
                code as i32,
                self.pass()
            );
        }
        set(&self.facts.deck_result, code);
    }
    /// The deck manager has just filled the player's deck.
    fn deck_resolved(self) {
        let data = self.call(0xb8_78c0, &[]);
        let player = if data == 0 { 0 } else { self.call(0xb8_7860, &[data]) };
        if player == 0 {
            return;
        }
        let (servant_map, equip_map) = (self.get64(player + 0x388), self.get64(player + 0x398));
        let (servants, equips) = (self.get64(player + 0x390) as u32, self.get64(player + 0x3a0) as u32);
        self.facts.deck_resolutions.fetch_add(1, Relaxed);
        set(&self.facts.deck_servants, servants);
        set(&self.facts.deck_equips, equips);
        say!(
            self,
            "portable.deck.resolved by the original (0xdd9cc0): {servants} Servant(s), {equips} Craft Essence(s) in the player's deck; pass={}",
            self.pass()
        );
        if servant_map != 0 && servants != 0 {
            let first = self.get64(servant_map);
            let [id, stage, copies] = [0x20, 0x28, 0x64].map(|at| self.get32(first + at));
            let (id, stage, copies, rarity) = (id & 0xffff, stage as i32, copies as i32, self.get8(first + 0x8c));
            say!(self, "portable.deck.servant first entry: Servant id {id}, stage {stage}, copies {copies}, rarity {rarity}");
        }
        if equip_map != 0 && equips != 0 {
            let id = self.get32(self.get64(equip_map) + 0x1c) & 0xffff;
            say!(self, "portable.deck.equip first entry: Craft Essence id {id}");
        }
    }
    /// What the game asks its sound engine to play.
    fn sound(self, function: u32) {
        let (watch, first) = (self.watch, self.this());
        let pass = |quote: &str| format!("{quote} pass={}", self.pass()).into_bytes();
        match function {
            0xd3_7330 if few(&watch.streams, 160) => {
                let (file, entry) = (self.string(first), self.string(first + 0x20));
                self.log_bytes(&[b"portable.audio.stream start \"", &file, b"\" \"", &entry, &pass("\"")]);
            }
            0xd3_2e40 if few(&watch.voices, 160) => {
                let (archive, entry) = (self.text(self.m.general(RDX)), self.text(self.m.general(R8)));
                let start = format!("portable.audio.voice play category {} \"", first & 0xff);
                self.log_bytes(&[start.as_bytes(), &archive, b"\" \"", &entry, &pass("\"")]);
            }
            0xd3_27e0 if few(&watch.effects, 160) => {
                self.log_bytes(&[b"portable.audio.effect play \"", &self.text(first), &pass("\"")]);
            }
            _ => {}
        }
    }
    /// The game opens a task: the requests to its title server are among them.
    fn title_request(self) {
        let at = self.m.general(RDX);
        let Some(start) = self.try_read::<16>(at).filter(|name| name.starts_with(b"NET_MGR_")) else { return };
        let name = [start, self.try_read(at.wrapping_add(16)).unwrap_or_default()].concat();
        let name: Vec<u8> = name.into_iter().take_while(|c| *c != 0).collect();
        {
            let mut seen = self.watch.requests.lock().unwrap_or_else(PoisonError::into_inner);
            let known = seen.iter().position(|(known, _)| *known == name).unwrap_or(seen.len());
            if known == seen.len() && known < 48 {
                seen.push((name.clone(), 0));
            }
            match seen.get_mut(known) {
                Some((_, lines)) if *lines < 3 => *lines += 1,
                _ => return,
            }
        }
        let mut frames = [0; 6];
        // SAFETY: see `log_bytes`; it writes at most that many.
        unsafe { (self.watch.host.frames)(self.m.cpu(), frames.as_mut_ptr(), 6) };
        let [a, b, c, d, e, f] = frames;
        let (manager, caller, pass) = (in_image(self.this()), self.caller() as u32, self.pass());
        let rest = format!(" opened by the game (manager {manager:x}, caller {caller:x}; frames {a:x} {b:x} {c:x} {d:x} {e:x} {f:x}) pass={pass}");
        self.log_bytes(&[b"portable.title_request task ", &name, rest.as_bytes()]);
    }
    /// In every pass: the manager of burst matching, and the menu.
    fn menu(self) {
        let now = self.get32(image(0x1c2_b0e0)) | self.get8(image(0x1c2_b10d)) << 16;
        if self.watch.burst.turn([now], 40).1 {
            say!(self, "portable.burst_matching state {} flag {} pass={}", now & 0xffff, now >> 16, self.pass());
        }
        let (scene, next) = (self.get32(image(0x1c5_6be0 + 0x234)), self.get32(image(0x1c8_1b70 + 0x84)));
        let [a, b, c] = [0x90, 0x91, 0x92].map(|at| self.get8(image(0x1c8_1b70 + at)));
        let flags = a | b << 8 | c << 16;
        let ([last, last_next, _], log) = self.watch.menu.turn([scene, next, flags], 400);
        if log {
            say!(self, "portable.sel_main scene {last:#x}->{scene:#x} task_scene={next:#x} end_flags={flags:#x} pass={}", self.pass());
        }
        if next != last_next && last_next != u32::MAX {
            // SAFETY: see `log_bytes`.
            unsafe { (self.watch.host.scene)(100, next) }
        }
    }
    /// Which step of the shutdown lets go of the registered textures, and which one clears the graphics object.
    fn shutdown_step(self, function: u32) {
        let Some(step) = STEPS.iter().position(|step| *step == function) else { return };
        let seen = || self.watch.steps.fetch_or(1 << step, Relaxed) >> step & 1 != 0;
        if !self.watch.shutdown.load(Relaxed) || seen() {
            return;
        }
        let registry = self.get64(REGISTRY);
        let entries = if registry == 0 { 0 } else { self.get64(registry + 8) };
        let graphics = self.get64(GRAPHICS);
        say!(self, "portable.shutdown step {function:x} entered: registry entries {entries}, graphics object {graphics:x}");
    }
    /// The named resources that the shutdown is about to let go of. The layout is not assumed: the words are logged as they are.
    fn registry(self) {
        let word = |at| self.try_read(at).map_or(0, u64::from_le_bytes);
        let (registry, graphics) = (word(REGISTRY), word(GRAPHICS));
        let list = |words: &[u64]| words.iter().map(|w| format!(" {w:x}")).collect::<String>();
        let head = self.words::<12>(registry);
        let shown = list(&head.unwrap_or_default());
        let pass = self.pass();
        say!(self, "portable.shutdown registry 1c10ae0={registry:x} graphics object 1cab090={graphics:x} pass={pass}; registry words:{shown}");
        let Some([first, ..]) = head else { return };
        if let Some(node) = self.words::<14>(first) {
            let text: String = node.iter().flat_map(|w| w.to_le_bytes()).map(|c| if printable(c) { c as char } else { '.' }).collect();
            say!(self, "portable.shutdown first registry node {first:x} words:{} text=\"{text}\"", list(&node));
            if let Some(object) = self.words::<14>(node[6]) {
                let count = object[12] as i32;
                say!(self, "portable.shutdown object of the first node (node word 6 = {:x}): reference count at +60 = {count}", node[6]);
            }
            for (k, ends) in node.windows(2).enumerate().skip(1) {
                let length = ends[1].checked_sub(ends[0]).filter(|n| (1..=64).contains(n));
                let bytes = length.and_then(|n| (0..n).map(|i| self.try_read::<1>(ends[0].wrapping_add(i)).map(|[c]| c)).collect::<Option<Vec<_>>>());
                if let Some(bytes) = bytes.filter(|bytes| bytes.iter().all(|c| printable(*c))) {
                    let text = String::from_utf8_lossy(&bytes);
                    say!(self, "portable.shutdown first registry node words {k}..{} are a text range: \"{text}\"", k + 1);
                }
            }
        }
        let mut at = first;
        for i in 0..24 {
            let Some(node) = self.words::<14>(at).filter(|_| at != registry) else { break };
            let name = node[2..6].iter().flat_map(|w| w.to_le_bytes()).take_while(|c| *c != 0);
            let name: String = name.map(|c| if printable(c) { c as char } else { '?' }).collect();
            let count = self.words::<14>(node[6]).map_or(-1, |object| object[12] as i32);
            say!(self, "portable.shutdown registry entry {i}: \"{name}\" object {:x} reference count {count}", node[6]);
            at = node[0];
        }
    }

    /// The game's mode manager, and the errors that it raises.
    fn mode(self, function: u32) {
        let (facts, this) = (self.facts, self.this());
        match function {
            0x27_e3b0 => {
                self.watch.control.store(this, Relaxed);
                set(&facts.mode_observed, 1);
                set(&facts.mode_main, self.get32(this));
                set(&facts.mode_sub, self.get32(this + 0x38));
                set(&facts.mode_main_phase, self.get32(this + 0x14));
                set(&facts.mode_sub_phase, self.get32(this + 0x54));
            }
            0x27_ea60 => {
                let (from_main, from_sub, pass) = (self.get32(this), self.get32(this + 0x38), self.pass());
                let [asked, mut to_sub] = [RDX, R8].map(|r| self.m.general(r) as u32);
                let to_main = if asked == 7 { from_main } else { asked };
                if to_sub == 0x34 && to_main < 7 {
                    /* the first one of the main mode's record */
                    to_sub = self.get32(image(0x131_48d0 + 56 * u64::from(to_main) + 0x28));
                }
                let count = facts.transition_count.fetch_add(1, Relaxed);
                if let Some(transition) = facts.transitions.get(count as usize) {
                    transition.iter().zip([from_main, from_sub, to_main, to_sub, pass]).for_each(|(fact, n)| set(fact, n));
                }
                // SAFETY: see `log_bytes`.
                unsafe { (self.watch.host.scene)(to_main, to_sub) };
                let [main_asked, main, sub_asked, sub] = [self.get8(this + 0x18), self.get32(this + 0x1c), self.get8(this + 0x48), self.get32(this + 0x4c)];
                say!(
                    self,
                    "MODE transition main {from_main} sub {from_sub} -> main {to_main} sub {to_sub} at pass {pass} (request flags: main {main_asked}->{main}, sub {sub_asked}->{sub})"
                );
                // SAFETY: see `log_bytes`.
                unsafe { (self.watch.host.resources)() };
            }
            0xaa_50a0 => {
                if facts.app_errors.fetch_add(1, Relaxed) == 0 {
                    let (number, pass, from) = (this as u32, self.pass(), self.caller());
                    set(&facts.app_error_number, number);
                    set(&facts.app_error_pass, pass);
                    say!(self, "MODE app_error_request({number}) first call at pass {pass} from {from:x}: the image asks for its error mode");
                }
            }
            0x25_69a0 => {
                let (number, sub, pass, from) = (this as u32, self.m.general(RDX) as u32, self.pass(), self.caller());
                match number {
                    920 => _ = facts.error_920.fetch_add(1, Relaxed),
                    949 => _ = facts.error_949.fetch_add(1, Relaxed),
                    _ => {}
                }
                let before = facts.errors.fetch_add(1, Relaxed);
                if before == 0 {
                    set(&facts.error_number, number);
                    set(&facts.error_sub_number, sub);
                    set(&facts.error_pass, pass);
                    set(&facts.error_site, from as u32);
                }
                if before < 16 {
                    say!(self, "ERROR raised by the image: number {number} sub {sub} at pass {pass} from {from:x}");
                }
            }
            0xaa_c3d0 if change(&facts.exit_observed, 1) => {
                let (pass, completion) = (self.pass(), self.get32(image(0x1f0_e120)));
                set(&facts.exit_pass, pass);
                set(&facts.exit_completion, completion);
                let control = self.watch.control.load(Relaxed);
                if control != 0 {
                    set(&facts.exit_change_requested, self.get8(control + 0x18));
                    set(&facts.exit_requested_main, self.get32(control + 0x1c));
                }
                let (asked, main) = (get(&facts.exit_change_requested), get(&facts.exit_requested_main));
                say!(self, "MODE SYSTEM_STARTUP exit callback at pass {pass}: task completion flag {completion}, main change requested {asked} (main {main})");
            }
            _ => {}
        }
    }

    /// Where the cabinet's services are there: the start of the game.
    fn start(self, function: u32) {
        let (facts, this) = (self.facts, self.this());
        match function {
            0x105_2320 if get(&facts.credit_observed) == 0 => {
                let config = self.get64(self.get64(this + 0x50)) + 0x44;
                let (free, coins, caller) = (self.get8(config + 2), self.get32(config + 0x10), self.caller() as u32);
                set(&facts.credit_observed, 1);
                set(&facts.credit_free_play, free);
                set(&facts.credit_coins, coins);
                set(&facts.credit_caller, caller);
                say!(self, "SETUP credit configuration first original read: coinToCredit={coins} freePlay={free} caller={caller:x}");
            }
            0x24_f9a0 if self.caller() == 0xaa_c46d => {
                let (free, coins) = (self.get8(this + 0xa), self.get32(this + 0x18));
                set(&facts.credit_exit_observed, 1);
                set(&facts.credit_exit_free_play, free);
                set(&facts.credit_exit_coins, coins);
                say!(self, "SETUP original exit credit validation: coinToCredit={coins} freePlay={free}; no condition overridden");
            }
            0xaa_c2f0 => self.data_task(self.get64(image(0x1c7_bd08))),
            0x82_2220 => self.file_task(this),
            0xd6_ec20 => self.startup_task(this),
            _ => {}
        }
    }
    fn data_task(self, task: u64) {
        let facts = self.facts;
        if task == 0 {
            return;
        }
        let [state, flags18, flags1c] = [0x110, 0x18, 0x1c].map(|at| self.get32(task + at));
        let mut changed = change(&facts.data_observed, 1);
        for (fact, now) in [(&facts.data_state, state), (&facts.data_flags18, flags18), (&facts.data_flags1c, flags1c)] {
            changed |= change(fact, now);
        }
        if changed {
            let [update, scheduler, pass] = [0x9c_ffe0, 0x28_4120, MAIN_LOOP].map(|f| self.entered(f));
            say!(self, "DATA task 9cf9c0 state110={state} flags18={flags18} flags1c={flags1c} update9cc2e0={update} scheduler284120={scheduler} pass={pass}");
        }
        if state != 5 {
            return;
        }
        let (handle, registry) = (self.get32(task + 0xc4), self.get64(image(0x1f0_b5f8)));
        if registry == 0 || handle == u32::MAX || registry.checked_add(u64::from(handle) * 40 + 24).is_none() {
            return;
        }
        let Some([_, _, last]) = self.words::<3>(registry + u64::from(handle) * 40) else { return };
        let flags = (last >> 32) as u32;
        let mut changed = change(&facts.pending_observed, 1);
        changed |= change(&facts.pending_handle, handle);
        changed |= change(&facts.pending_flags, flags);
        if changed {
            say!(self, "DATA state5 CMN_ALL first resource handle={handle} flags14={flags} completeBit={}", flags & 1);
        }
    }
    /// The game's task for the files of its local network.
    fn file_task(self, task: u64) {
        let (facts, client) = (self.facts, image(0x1c5_5310));
        let (state, result, server) = (self.get32(task + 0x84), self.get32(task + 0x80), self.get8(task + 0x88));
        let [client_state, client_result, connected] = [0x50, 0x54, 0x2c].map(|at| self.get32(client + at));
        let mut changed = change(&facts.lfs_observed, 1);
        for (fact, now) in [
            (&facts.lfs_state, state),
            (&facts.lfs_result, result),
            (&facts.lfs_client_state, client_state),
            (&facts.lfs_client_result, client_result),
            (&facts.lfs_client_connected, connected),
        ] {
            changed |= change(fact, now);
        }
        set(&facts.lfs_server, server);
        facts.lfs_updates.fetch_add(1, Relaxed);
        let pass = self.pass();
        if matches!(state, 6 | 7) && get(&facts.lfs_finished) == 0 {
            set(&facts.lfs_finished, pass);
        }
        if changed {
            let countdown = self.get32(task + 0xa4) as i32;
            say!(
                self,
                "NETWORK lfs task 822220 state={state} result={result} server={server} countdown={countdown}; client state={client_state} result={client_result} connected={connected}; pass={pass}"
            );
        }
    }
    fn startup_task(self, task: u64) {
        let facts = self.facts;
        let (state, countdown, passes) = (self.get32(task + 8), self.get32(task + 0x10), self.entered(0xd6_ec20));
        let mut changed = get(&facts.startup_observed) == 0;
        changed |= change(&facts.startup_state, state);
        set(&facts.startup_countdown, countdown);
        if state == 3 {
            if get(&facts.startup_armed_at) == 0 {
                set(&facts.startup_armed_at, passes.wrapping_add(1));
            }
            if passes & 127 == 0 {
                say!(self, "STARTUP progress taskPasses={passes} mainPasses={} state={state}", self.pass());
            }
        }
        for i in 0..CHECKS {
            let check = self.get64(task + 0x20 + 0x10 * i as u64);
            if check == 0 {
                continue;
            }
            let counter = self.get32(check + if i == 6 { 0x18 } else { 0x10 });
            let result = match i {
                0 => self.get8(check + 0x14),
                2 | 5 | 8 => self.get32(check + 0x14),
                _ => 0,
            };
            let second = if matches!(i, 5 | 6) { self.get32(check + 0x1c) } else { 0 };
            changed |= change(&facts.check_armed[i], self.get8(check + 8));
            changed |= change(&facts.check_state[i], counter);
            changed |= change(&facts.check_result[i], result);
            changed |= change(&facts.check_second[i], second);
        }
        if changed {
            say!(self, "STARTUP task d6ec20 state={state} pass={} networkCountdown={}", self.pass(), countdown as i32);
            for i in 0..CHECKS {
                let [armed, status, detail, second] = [&facts.check_armed, &facts.check_state, &facts.check_result, &facts.check_second].map(|of| get(&of[i]));
                let (status, second) = (status as i32, second as i32);
                say!(self, "STARTUP check {i} armed={armed} status={status} detail={detail} secondStatus={second}");
            }
        }
        set(&facts.startup_observed, 1);
    }
}
fn printable(c: u8) -> bool {
    (0x20..0x7f).contains(&c)
}

/// The C functions of the header.
mod ffi {
    use super::*;

    /// # Safety
    /// The host's functions are what `guest_watch.h` says; the facts stay until `fgo_watch_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_watch_create(host: *const Host) -> *mut Watch {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Watch {
            host,
            control: AtomicU64::default(),
            shutdown: AtomicBool::default(),
            steps: AtomicU32::default(),
            card_read: Topic::default(),
            selector: Topic::default(),
            gp_window: Topic::default(),
            deck_manager: Topic::default(),
            card_entry: Topic::default(),
            sortie: Topic::default(),
            burst: Topic::default(),
            menu: Topic::default(),
            streams: AtomicU32::default(),
            voices: AtomicU32::default(),
            effects: AtomicU32::default(),
            deck_reads: AtomicU32::default(),
            grants: AtomicU32::default(),
            credits: AtomicU32::default(),
            draw_lists: AtomicU32::default(),
            requests: Mutex::default(),
        }))
    }
    /// # Safety
    /// `watch` is from `fgo_watch_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_watch_destroy(watch: *mut Watch) {
        if !watch.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(watch) });
        }
    }
    /// # Safety
    /// `watch` is from `fgo_watch_create`, and `cpu` the calling thread's state, whose stack begins with a return address.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_watch_enter(watch: *const Watch, cpu: *mut Cpu, function: u32, main: u32) -> u32 {
        // SAFETY: the caller's.
        let look = unsafe { Look { watch: &*watch, facts: &*(*watch).host.facts, m: Machine::new(cpu) } };
        let begins = look.watch.host.portable != 0 && look.screens(function, main != 0);
        look.mode(function);
        if look.watch.host.arcade != 0 {
            look.start(function);
        }
        begins.into()
    }
}
