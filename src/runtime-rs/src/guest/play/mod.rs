//! What a PC answers to the game where the cabinet had a card reader, a title server, a card printer and a card tray
//! (contract: `src/guest/boot/executor/guest_play.h`). The game's own functions do everything else, and are called from here
//! by their address in its image; how each was understood is in `guest_play.inc`.
//!
//! No reference to the state and no borrow of it is held over such a call: the game can come back here from it.
mod deck;
mod enhance;
mod entry;
mod events;
mod growth;
mod present;
mod quests;
mod reader;
mod shop;
mod shutdown;
mod sortie;
mod summon;

use super::eh::machine::{Cpu, Machine, RAX, RCX};
use crate::{
    Status,
    blob::{ArcadeStorage, Result},
    boot_files::Files,
    card_box,
    local_chapter::Boss,
    local_event::Quest,
    local_master::Card,
    local_profile::Reader,
    local_quest::Record,
    local_shop::Good,
};
use std::{
    cell::{Cell, OnceCell, RefCell},
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
};

/// `fgo_play_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    call: unsafe extern "C" fn(*mut Cpu, u64, *const u64, u32) -> u64,
    call_raising: unsafe extern "C" fn(*mut Cpu, u64, u64) -> u32,
    log: unsafe extern "C" fn(*const c_char),
    pass: unsafe extern "C" fn() -> u32,
    now: unsafe extern "C" fn() -> u64,
    files_lock: unsafe extern "C" fn(u32),
    storage: *const ArcadeStorage,
    reader: *mut Reader,
    files: *mut Files,
    seed: *const u32,
}
/// `fgo_play_choices`
#[repr(C)]
pub struct CChoices {
    events: [*const c_char; 4],
    title_server: u8,
    drawn_starter: u8,
    no_sortie_draw: u8,
    no_quests: u8,
    original_shutdown: u8,
    no_deck: u8,
    no_growth: u8,
    unused: u8,
}
struct Choices {
    events: Vec<u8>,
    /// Rows that replace the lists of the start answer.
    rows: [Option<Vec<u8>>; 3],
    title_server: bool,
    drawn_starter: bool,
    sortie_draw: bool,
    quests: bool,
    shutdown_order: bool,
    deck: bool,
    growth: bool,
}
/// `fgo_play_counts`, for the report of the run.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Counts {
    reader: reader::Counts,
    free_play: u32,
    entries: u32,
    entry_status: u32,
    entry_pass: u32,
    deck_bound: u32,
    deck_reads: u32,
    deck_cards: u32,
    deck_issued: u32,
    deck_owned: u32,
    deck_refused: u32,
    shutdown_items: u32,
    shutdown_sprites: u32,
}

/// Things that are logged a few times only.
#[derive(Default)]
struct Noted {
    stamp: Cell<bool>,
    sprites: Cell<u32>,
    refusals: Cell<u32>,
    issues: Cell<u32>,
}
/// `fgo_play`. The game's main thread has all of it, but for `reader`: any thread, one at a time.
pub struct Play {
    host: Host,
    choices: Choices,
    reader: Cell<reader::Counts>,
    counts: Cell<Counts>,
    noted: Noted,
    /// This player was already registered when they came in.
    returning: Cell<bool>,
    summon: summon::State,
    start_asked: Cell<bool>,
    /// The quests of the installation.
    quests: OnceCell<(Vec<Quest>, Vec<Boss>)>,
    lottery: sortie::Lottery,
    /// The cards that the last sortie was answered with, until the game has taken them.
    offered: RefCell<Option<Vec<Card>>>,
    /// The results that the game computed for its last battle, until it has taken the answer.
    results: RefCell<Option<Vec<Record>>>,
    titles: [quests::Title; quests::TITLES],
    /// When the player's quests are logged.
    quests_logged_at: Cell<u32>,
    growth: growth::State,
    /// What the shop sells.
    goods: OnceCell<Vec<Good>>,
    shutdown: shutdown::State,
}
impl Play {
    fn new(host: Host, choices: Choices) -> Self {
        Self {
            host,
            choices,
            reader: Cell::default(),
            counts: Cell::default(),
            noted: Noted::default(),
            returning: Cell::default(),
            summon: summon::State::default(),
            start_asked: Cell::default(),
            quests: OnceCell::new(),
            lottery: sortie::Lottery::default(),
            offered: RefCell::default(),
            results: RefCell::default(),
            titles: quests::titles(),
            quests_logged_at: Cell::default(),
            growth: growth::State::default(),
            goods: OnceCell::new(),
            shutdown: shutdown::State::default(),
        }
    }
    fn log(&self, text: Arguments) {
        let text = CString::new(text.to_string()).unwrap_or_default();
        // SAFETY: the promise of `fgo_play_create`.
        unsafe { (self.host.log)(text.as_ptr()) }
    }
    fn pass(&self) -> u32 {
        // SAFETY: the same.
        unsafe { (self.host.pass)() }
    }
    fn count(&self, change: impl FnOnce(&mut Counts)) {
        let mut counts = self.counts.get();
        change(&mut counts);
        self.counts.set(counts);
    }
    /// The selected Master's storage, if it can be read.
    fn stored(&self) -> Option<&ArcadeStorage> {
        // SAFETY: the same.
        unsafe { self.host.storage.as_ref() }.filter(|s| s.read.is_some())
    }
    /// The same, if it can also be written.
    fn storage(&self) -> Option<&ArcadeStorage> {
        self.stored().filter(|s| s.write.is_some())
    }
    /// What came after the C++ version, which the comparison with it leaves out with `no_growth`.
    fn keeps_chapters(&self) -> bool {
        self.choices.quests && self.choices.growth
    }
    /// The local number of the player.
    fn seed(&self) -> u32 {
        // SAFETY: the promise of `fgo_play_create`; the host changes it between two of the game's functions.
        unsafe { *self.host.seed }
    }
    /// The player's Master is registered: now, or before.
    fn registered(&self) -> bool {
        self.summon.committed.get() || self.returning.get()
    }
    fn reset(&self) {
        self.summon.reset();
        self.start_asked.set(false);
        self.results.take();
        self.returning.set(false);
        self.growth.reset();
    }
}
/// Counts one more; whether it is among the first `limit`.
fn few(noted: &Cell<u32>, limit: u32) -> bool {
    noted.replace(noted.get().wrapping_add(1)) < limit
}
/// `fgo_status`, as it is logged.
fn number<T>(result: &Result<T>) -> u32 {
    result.as_ref().err().map_or(Status::Ok, |e| *e) as u32
}

const IMAGE: u64 = 0x1_4000_0000;
const IMAGE_BYTES: u64 = 0x203_9000;
/// The address of something in the game's image.
const fn image(at: u64) -> u64 {
    IMAGE + at
}
/// Where in the image this is; an address outside of it stays what it is.
fn in_image(address: u64) -> u64 {
    if (IMAGE..IMAGE + IMAGE_BYTES).contains(&address) { address - IMAGE } else { address }
}
/// The record of the player.
const PLAYER: u64 = image(0x1c9_2b10);

/// The game is about to enter a function: its thread's registers, and the memory.
#[derive(Clone, Copy)]
struct Turn<'a> {
    play: &'a Play,
    m: Machine,
}
macro_rules! say {
    ($to:expr, $($text:tt)*) => { $to.log(format_args!($($text)*)) };
}
use say;
impl Turn<'_> {
    fn log(self, text: Arguments) {
        self.play.log(text)
    }
    fn pass(self) -> u32 {
        self.play.pass()
    }
    fn get8(self, at: u64) -> u8 {
        self.m.memory.get(at)
    }
    fn get32(self, at: u64) -> u32 {
        self.m.memory.get(at)
    }
    fn get64(self, at: u64) -> u64 {
        self.m.memory.get(at)
    }
    fn set8(self, at: u64, value: u8) {
        self.m.memory.set(at, value)
    }
    fn set32(self, at: u64, value: u32) {
        self.m.memory.set(at, value)
    }
    fn set64(self, at: u64, value: u64) {
        self.m.memory.set(at, value)
    }
    fn write(self, at: u64, bytes: &[u8]) {
        self.m.memory.copy(at, bytes.as_ptr() as u64, bytes.len())
    }
    fn clear(self, at: u64, bytes: u64) {
        (at..at + bytes).for_each(|a| self.set8(a, 0))
    }
    fn bytes<const N: usize>(self, at: u64) -> [u8; N] {
        std::array::from_fn(|i| self.get8(at + i as u64))
    }
    /// The function's first argument: mostly the object that it belongs to.
    fn this(self) -> u64 {
        self.m.general(RCX)
    }
    /// Where it was called from.
    fn caller(self) -> u64 {
        in_image(self.get64(self.m.stack()))
    }
    fn called_by(self, function: u64, bytes: u64) -> bool {
        (function..function + bytes).contains(&self.caller())
    }
    /// Calls a function of the game.
    fn call(self, function: u64, arguments: &[u64]) -> u64 {
        // SAFETY: the promise of `fgo_play_create`; the host reads `arguments` before the call.
        unsafe { (self.play.host.call)(self.m.cpu(), function, arguments.as_ptr(), arguments.len() as u32) }
    }
    fn asks(self, function: u64, arguments: &[u64]) -> bool {
        self.call(function, arguments) & 0xff != 0
    }
    /// Calls a virtual function of the game.
    fn call_slot(self, object: u64, slot: u64, arguments: &[u64]) -> u64 {
        self.call(self.get64(self.get64(object) + 8 * slot).wrapping_sub(IMAGE), arguments)
    }
    /// The two numbers of a card, as the game reads them from its record.
    fn card(self, record: u64) -> Card {
        Card { word0: self.call(0xdd_cc50, &[record]) as u16, word1: self.call(0xdd_ccc0, &[record]) as u16 }
    }
    /// Does it with room on the game's stack for `bytes` and what is written after it, below everything that is in use.
    fn with_room<T>(self, bytes: u64, act: impl FnOnce(u64) -> T) -> T {
        let stack = self.m.stack();
        let room = (stack - 0x400 - bytes) & !15;
        self.m.set_stack(if bytes == 0 { stack - 0x500 } else { room - 0x100 });
        let result = act(room);
        self.m.set_stack(stack);
        result
    }
    /// The function returns this, without having run.
    fn answer(self, value: u64) -> bool {
        self.m.set_general(RAX, value);
        self.leave()
    }
    fn leave(self) -> bool {
        self.m.set_stack(self.m.stack() + 8);
        true
    }

    fn enter(self, function: u32) -> bool {
        let play = self.play;
        let has_reader = !play.host.reader.is_null();
        match function {
            0x88_be70 if has_reader => entry::pay(self),
            0x88_96e0 if has_reader => return entry::login_step(self),
            0xaf_8240 if has_reader => return entry::ask(self),
            0xdd_f430 => deck::issue(self),
            0xdd_9cc0 => growth::deck(self),
            0xdd_a3a0 => return growth::deck_done(self, function),
            0x28_4840 | 0x7e_76e0 | 0x7e_76a0 | 0x7e_7100 => return deck::tray(self, function),
            0xbf_7eb0 | 0x28_69b0 | 0xd3_d580 | 0xd3_ecb0 | 0xaa_1fb0 | 0xd4_7c90 => return shutdown::order(self, function),
            _ if !play.choices.title_server => {}
            0x24_ef20 => return summon::stamp_source(self),
            0xaf_ff20 => return summon::ask(self),
            0xaf_6160 => return summon::answer(self),
            0xb0_36f0 => return events::ask(self),
            0xaf_8920 => return events::answer(self),
            0x65_b400 if play.choices.quests && play.choices.growth => return shop::refresh(self),
            0xde_69f0 if play.choices.quests && play.choices.growth => return shop::no_help(self),
            0x9c_dff0 => sortie::load_lottery(self),
            0xe4_b280 => return sortie::lottery_text(self),
            0xb1_6e00 if play.choices.quests => quests::capture(self),
            _ if play.choices.quests => return quests::title(self, function),
            _ => {}
        }
        false
    }
}

pub mod ffi {
    use super::*;

    /// # Safety
    /// `play` is from `fgo_play_create`, and `cpu` the calling thread's state, whose stack begins with a return address.
    unsafe fn turn<'a>(play: *const Play, cpu: *mut Cpu) -> Turn<'a> {
        // SAFETY: the caller's.
        unsafe { Turn { play: &*play, m: Machine::new(cpu) } }
    }

    /// # Safety
    /// The host's functions are what `guest_play.h` says; what it points to stays until `fgo_play_destroy`. The choices' texts
    /// are C strings or null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_create(host: *const Host, choices: *const CChoices) -> *mut Play {
        // SAFETY: the caller's.
        unsafe {
            let c = &*choices;
            let [events, rows @ ..] = c.events.map(|text| (!text.is_null()).then(|| CStr::from_ptr(text).to_bytes().to_vec()));
            let choices = Choices {
                events: events.unwrap_or_default(),
                rows,
                title_server: c.title_server != 0,
                drawn_starter: c.drawn_starter != 0,
                sortie_draw: c.no_sortie_draw == 0,
                quests: c.no_quests == 0,
                shutdown_order: c.original_shutdown == 0,
                deck: c.no_deck == 0,
                growth: c.no_growth == 0,
            };
            let play = Box::new(Play::new(*host, choices));
            summon::read_pool(&play);
            card_box::connect((*host).storage, (*host).files, (*host).files_lock);
            Box::into_raw(play)
        }
    }
    /// # Safety
    /// `play` is from `fgo_play_create`, and not used afterwards; or null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_destroy(play: *mut Play) {
        if !play.is_null() {
            card_box::disconnect();
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(play) });
        }
    }
    /// # Safety
    /// `play` is from `fgo_play_create`; called with the lock of the reader. `out` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_counts_get(play: *const Play, out: *mut Counts) {
        // SAFETY: the caller's.
        unsafe { out.write(Counts { reader: (*play).reader.get(), ..(*play).counts.get() }) }
    }
    /// # Safety
    /// See `turn`; one thread at a time, and the host's reader is used by no other.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_reader(play: *const Play, cpu: *mut Cpu, function: u32) -> u32 {
        // SAFETY: the caller's.
        unsafe {
            let turn = turn(play, cpu);
            turn.play.host.reader.as_mut().is_some_and(|reader| reader::ask(turn, reader, function)).into()
        }
    }
    /// # Safety
    /// See `turn`; the game's main thread.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_call(play: *const Play, cpu: *mut Cpu, function: u32) -> u32 {
        // SAFETY: the caller's.
        unsafe { turn(play, cpu) }.enter(function).into()
    }
    /// # Safety
    /// `play` is from `fgo_play_create`; the game's main thread, between two of its functions.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_pass(play: *const Play) {
        // SAFETY: the caller's.
        let play = unsafe { &*play };
        // SAFETY: the same.
        growth::watch(play, unsafe { super::super::eh::machine::Memory::open() });
        let at = play.quests_logged_at.get();
        if at != 0 && play.pass() >= at {
            play.quests_logged_at.set(0);
            // SAFETY: the same.
            quests::log_records(play, unsafe { super::super::eh::machine::Memory::open() });
        }
    }
    /// # Safety
    /// See `fgo_play_pass`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_registration(play: *const Play, state: u32) {
        // SAFETY: the caller's.
        summon::register(unsafe { &*play }, state);
    }
    /// # Safety
    /// See `turn`; the game's main thread.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_shutdown(play: *const Play, cpu: *mut Cpu) {
        // SAFETY: the caller's.
        shutdown::begin(unsafe { turn(play, cpu) });
    }
    /// # Safety
    /// See `fgo_play_pass`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_play_reset(play: *const Play) {
        // SAFETY: the caller's.
        unsafe { &*play }.reset();
    }
}
