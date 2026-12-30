//! The PC front end: the menu over the original's attract screens, Master creation, and the panel and loading screen that
//! cover what the player need not see (contract and session lifecycle: `src/runtime/frontend/pc_frontend.h`).
mod draw;
pub(crate) mod view;

use crate::{
    Status,
    engine::{Cue, HostEvent, KEY_DOWN, Layer, POINTER_DOWN, Picture, Pointer, TYPED},
    game_input::{Direction, Pad, Repeat, key, pad},
    master_create::{self as create, NAME_CHARS, Name, Problem, Refused},
    profile_store::{Info, State},
};
use draw::{Fonts, Hit};

/// `fgo_frontend_phase`.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(u32)]
enum Phase {
    Menu = 0,
    Starting = 1,
    InGame = 2,
    Closing = 3,
}
#[derive(Clone, Copy, PartialEq, Debug)]
enum Screen {
    Main,
    Load,
    About,
    Create,
}
#[derive(Clone, Copy, PartialEq, Debug)]
enum Dialog {
    New = 1,
    Delete,
    Exit,
    Message,
}
impl Dialog {
    fn buttons(self) -> usize {
        if self == Self::Message { 1 } else { 2 }
    }
}
/// The steps of Master creation.
#[derive(Clone, Copy, PartialEq, Debug)]
enum Step {
    Slot,
    Name,
    Look,
    Confirm,
}
const STEP_TITLES: [&str; 4] = ["Save slot", "Name", "Appearance", "Confirm"];
/// Where Master creation was opened, for its Back.
#[derive(Clone, Copy, PartialEq, Debug)]
enum From {
    Menu,
    Load,
    /// With the slot chosen there.
    LoadedSlot,
}
/// What the Starting panel hides of the original.
#[derive(Clone, Copy, PartialEq, Debug)]
enum Cover {
    None,
    /// A registered Master's card read and confirmation.
    Selector,
    /// The registration of a Master created here.
    Registration,
}
impl Cover {
    /// Then the game is shown anyway.
    fn longest_ns(self) -> u64 {
        if self == Self::Registration { 90_000_000_000 } else { 20_000_000_000 }
    }
}

const CONTINUE: usize = 0;
const NEW: usize = 1;
const LOAD: usize = 2;
const SETTINGS: usize = 3;
const ABOUT: usize = 4;
const EXIT: usize = 5;
const MAIN: [&str; 6] = ["Continue", "New Game", "Load Game", "Settings", "About", "Exit Game"];
const PLAY: usize = 0;
const DELETE: usize = 1;
const BACK: usize = 2;
const LOAD_BUTTONS: [&str; 3] = ["Play", "Delete", "Back"];
/// The on-screen keyboard's last row.
const KEY_PAGE: usize = 0;
const KEY_SPACE: usize = 1;
const KEY_DELETE: usize = 2;
const KEY_DONE: usize = 3;
const KEY_ACTIONS: [&str; 4] = ["Page", "Space", "Delete", "Done"];
const LOOKS: [&str; 2] = ["Male", "Female"];
const LOOK_DETAILS: [&str; 2] = ["Male Master", "Female Master"];
/// The appearance step's Back; the confirmation has 0 and 1.
const LOOK_BACK: usize = 2;
/// The game's mode table.
const ATTRACT: u32 = 1;
const GAME: u32 = 2;
const SHUTDOWN: u32 = 6;
const SELECTOR: u32 = 7;
const MAX_SLOTS: usize = 32;
/// The start-up task's last state.
const LAST_STATE: u32 = 12;
const FULL_NAME: &str = "A Master name has at most 12 characters.";
const _: () = assert!(NAME_CHARS == 12);

/// Master creation: one value for its whole course.
struct Creation {
    step: Step,
    from: From,
    slot_focus: usize,
    /// None: a new one.
    slot: Option<usize>,
    /// The name field has the focus, not the keyboard.
    field: bool,
    name: Name,
    look: usize,
    button: usize,
    /// The game is looking at the name.
    checking: bool,
    problem: String,
    page: usize,
    /// `create::rows(page)`: the actions, whose number `column` then is.
    row: usize,
    column: usize,
}
impl Creation {
    fn new() -> Self {
        Self {
            step: Step::Slot,
            from: From::Menu,
            slot_focus: 0,
            slot: None,
            field: false,
            name: Name::default(),
            look: 0,
            button: 0,
            checking: false,
            problem: String::new(),
            page: 0,
            row: 0,
            column: 0,
        }
    }
    fn on_actions(&self) -> bool {
        self.row >= create::rows(self.page)
    }
    /// The next page, on the action row or on a key as before.
    fn turn_page(&mut self) {
        let actions = self.on_actions();
        self.page = (self.page + 1) % create::PAGES;
        let rows = create::rows(self.page);
        self.row = if actions { rows } else { self.row.min(rows - 1) };
    }
    fn typed(&mut self, result: Result<(), Refused>) {
        if result == Err(Refused::Full) {
            self.problem = FULL_NAME.into();
        }
    }
    fn refuse(&mut self, problem: Problem, bad: Option<char>) {
        self.problem = match bad {
            Some(c) if problem == Problem::Character => {
                format!("\"{c}\" cannot be used in a Master name: kana, letters (with accents), digits and common symbols only.")
            }
            _ => problem.text().into(),
        };
    }
    fn move_key(&mut self, to: Direction) {
        const ACTIONS: usize = KEY_ACTIONS.len();
        let rows = create::rows(self.page);
        let count = if self.on_actions() { ACTIONS } else { create::COLUMNS };
        self.field = to == Direction::Up && self.row == 0;
        match to {
            Direction::Up if self.field => {}
            Direction::Up => {
                if self.on_actions() {
                    self.column = self.column * create::COLUMNS / ACTIONS;
                }
                self.row -= 1;
            }
            Direction::Down if self.row < rows => {
                self.row += 1;
                if self.row == rows {
                    self.column = self.column * ACTIONS / create::COLUMNS;
                }
            }
            Direction::Down => {}
            Direction::Left => self.column = (self.column + count - 1) % count,
            Direction::Right => self.column = (self.column + 1) % count,
        }
    }
}

/// `fgo_frontend_counters`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(crate) struct Counters {
    redraws: u64,
    sessions_started: u64,
    sessions_ended: u64,
    starts_cancelled: u64,
    slots_created: u64,
    slots_removed: u64,
    play_refusals: u64,
    masters_created: u64,
    names_refused: u64,
    registrations_unfinished: u64,
    redraw_ms_max: f64,
}

struct Frontend {
    host: view::Host,
    /// For the host once this front end is no longer borrowed: it may answer from inside that call.
    question: Option<String>,
    platform: String,
    build: String,
    root: String,
    now: u64,
    phase: Phase,
    screen: Screen,
    dialog: Option<Dialog>,
    dialog_focus: usize,
    dialog_title: String,
    dialog_body: String,
    /// The slot a Delete dialog is about.
    doomed: Option<usize>,
    main_focus: usize,
    /// `slots.len()`: the "new Master" row.
    slot_focus: usize,
    slot_scroll: usize,
    load_button: usize,
    slots: Vec<Info>,
    continue_slot: Option<usize>,
    notice: String,
    notice_until: u64,
    playing_id: String,
    playing_name: String,
    game_mode: u32,
    /// The game left its start-up mode.
    attract_seen: bool,
    cover: Cover,
    /// The original selector's state while a session starts.
    selector: Option<u32>,
    /// When the game's session began behind the panel.
    covered_since: Option<u64>,
    creation: Creation,
    repeat: Repeat,
    pad_before: u32,
    /// The last input came from a gamepad: the hints follow it.
    pad_input: bool,
    /// The renderer draws the screens.
    external: bool,
    loading: bool,
    task_state: Option<u32>,
    /// Step and size of the loading screen as drawn.
    loading_drawn: Option<(usize, [u32; 2])>,

    view: [u32; 2],
    k: f32,
    fonts: Fonts,
    picture: Picture,
    bar: Picture,
    dirty: bool,
    hits: Vec<Hit>,
    counters: Counters,
}

/// What a C buffer of `room` bytes holds of it, in whole characters.
fn cut(mut text: String, room: usize) -> String {
    let end = (0..=text.len().min(room - 1)).rev().find(|&i| text.is_char_boundary(i)).unwrap_or(0);
    text.truncate(end);
    text
}
fn playable(s: &Info) -> bool {
    s.state() != State::Damaged && !s.in_use()
}
/// A Master can be created in it.
fn vacant(s: &Info) -> bool {
    s.state() == State::Empty && !s.in_use()
}
fn slot_name(s: &Info) -> &str {
    let label = |other| if s.label().is_empty() { other } else { s.label() };
    match s.state() {
        _ if !s.name().is_empty() => s.name(),
        State::Empty => label("New Master"),
        _ => label(s.id()),
    }
}
fn cards(n: u16) -> String {
    format!("{n} card{}", if n == 1 { "" } else { "s" })
}
fn duration(seconds: u64) -> String {
    match seconds {
        3600.. => format!("{} h {:02} min", seconds / 3600, seconds / 60 % 60),
        60.. => format!("{} min", seconds / 60),
        _ => "< 1 min".into(),
    }
}
fn slot_detail(s: &Info) -> String {
    let mut detail = match s.state() {
        State::Empty => "Not registered yet: the game's registration starts with it".into(),
        State::Provisional => "Registration not finished".into(),
        State::Registered => format!("{} ({} issued)", cards(s.cards()), s.issued()),
        State::Damaged => return format!("Damaged: {}", if s.problem().is_empty() { "a record does not verify" } else { s.problem() }),
    };
    detail += &format!("  ·  Created {}", view::date(s.created()));
    if s.last_played() != 0 {
        detail += &format!("  ·  Last played {}", view::date(s.last_played()));
    }
    if s.play_time() != 0 {
        detail += &format!("  ·  {}", duration(s.play_time()));
    }
    detail
}
fn step_in(at: usize, to: Direction, count: usize) -> usize {
    match to {
        Direction::Up | Direction::Left => (at + count - 1) % count,
        Direction::Down | Direction::Right => (at + 1) % count,
    }
}

impl Frontend {
    fn new(host: view::Host, platform: String, build: String, root: String) -> Self {
        let mut f = Self {
            host,
            question: None,
            platform: cut(platform, 64),
            build: cut(build, 96),
            root: cut(root, 512),
            now: 0,
            phase: Phase::Menu,
            screen: Screen::Main,
            dialog: None,
            dialog_focus: 0,
            dialog_title: String::new(),
            dialog_body: String::new(),
            doomed: None,
            main_focus: 0,
            slot_focus: 0,
            slot_scroll: 0,
            load_button: PLAY,
            slots: Vec::new(),
            continue_slot: None,
            notice: String::new(),
            notice_until: 0,
            playing_id: String::new(),
            playing_name: String::new(),
            game_mode: 0,
            attract_seen: false,
            cover: Cover::None,
            selector: None,
            covered_since: None,
            creation: Creation::new(),
            repeat: Repeat::default(),
            pad_before: 0,
            pad_input: false,
            external: false,
            loading: false,
            task_state: None,
            loading_drawn: None,
            view: [0; 2],
            k: 0.0,
            fonts: Fonts::default(),
            picture: Picture::default(),
            bar: Picture::default(),
            dirty: true,
            hits: Vec::new(),
            counters: Counters::default(),
        };
        f.refresh_slots();
        f.focus_start();
        f
    }
    fn visible(&self) -> bool {
        matches!(self.phase, Phase::Menu | Phase::Starting)
    }
    fn game_running(&self) -> bool {
        self.game_mode == GAME
    }
    fn focus_start(&mut self) {
        self.main_focus = if self.continue_slot.is_some() { CONTINUE } else { NEW };
    }
    fn notify(&mut self, text: impl Into<String>, seconds: u64) {
        (self.notice, self.notice_until, self.dirty) = (cut(text.into(), 240), self.now.wrapping_add(seconds * 1_000_000_000), true);
    }
    fn current_notice(&self) -> Option<&str> {
        (!self.notice.is_empty() && self.now < self.notice_until).then_some(&self.notice)
    }
    fn refresh_slots(&mut self) {
        self.slots = self.host.list(MAX_SLOTS).unwrap_or_default();
        /* the playable Master played last, else the newest */
        let candidates = self.slots.iter().enumerate().filter(|(_, s)| playable(s) && matches!(s.state(), State::Registered | State::Provisional));
        self.continue_slot = candidates.max_by_key(|(_, s)| (s.last_played(), s.created())).map(|(i, _)| i);
        self.slot_focus = self.slot_focus.min(self.slots.len());
        self.dirty = true;
    }
    fn main_enabled(&self, item: usize) -> bool {
        match item {
            CONTINUE => self.continue_slot.is_some(),
            SETTINGS => self.host.has_settings(),
            _ => true,
        }
    }
    fn ask(&mut self, dialog: Dialog, title: &str, body: impl Into<String>, focus: usize) {
        (self.dialog, self.dialog_focus, self.dirty) = (Some(dialog), focus, true);
        (self.dialog_title, self.dialog_body) = (title.into(), cut(body.into(), 480));
    }
    fn message(&mut self, title: &str, body: impl Into<String>) {
        self.ask(Dialog::Message, title, body, 0);
        self.host.cue(Cue::Error);
    }

    /* ---- actions ---- */

    fn start(&mut self, id: String, name: String, cover: Cover) {
        (self.playing_id, self.playing_name, self.cover) = (id, cut(name, 96), cover);
        (self.phase, self.dialog, self.covered_since, self.dirty) = (Phase::Starting, None, None, true);
        self.selector = None;
        self.notice.clear();
    }
    fn play(&mut self, slot: usize) {
        let s = &self.slots[slot];
        if !playable(s) {
            let why = if s.in_use() { "Another game process is using this save." } else { "Its save does not verify. It is kept unchanged; restore one of its backups with the profiles tool." };
            return self.message("This Master cannot be played", why);
        }
        let (id, name) = (s.id().to_owned(), slot_name(s).to_owned());
        let cover = if s.state() == State::Registered { Cover::Selector } else { Cover::None };
        match self.host.play(&id) {
            Ok(()) => self.start(id, name, cover),
            Err(why) => {
                self.counters.play_refusals += 1;
                self.message("The save could not be opened", why.unwrap_or_else(|| "The Master's save could not be opened.".into()));
                self.refresh_slots();
            }
        }
    }
    fn create_and_play(&mut self) {
        let Ok(id) = self.host.create() else { return self.message("No new save", "A new Master save could not be created in the profiles folder.") };
        self.counters.slots_created += 1;
        self.refresh_slots();
        match self.slots.iter().position(|s| s.id() == id) {
            Some(slot) => self.play(slot),
            None => self.message("No new save", "The new save was created but cannot be found again."),
        }
    }
    /// Master creation, in a slot already chosen or from the choice of one.
    fn enter_creation(&mut self, slot: Option<usize>, from: From) {
        self.refresh_slots();
        let mut c = Creation { from, field: !self.pad_input, slot_focus: self.creation.slot_focus, ..Creation::new() };
        if let Some(s) = slot.and_then(|i| self.slots.get(i)) {
            (c.slot, c.step) = (slot, Step::Name);
            c.name.insert_text(s.name()); /* an unfinished registration's */
        } else {
            c.slot_focus = self.slots.iter().position(vacant).unwrap_or(self.slots.len());
        }
        (self.creation, self.screen, self.dialog, self.dirty) = (c, Screen::Create, None, true);
    }
    fn creation_back(&mut self) {
        let c = &mut self.creation;
        c.problem.clear();
        (c.checking, c.button, self.dirty) = (false, 0, true);
        c.step = match c.step {
            Step::Name if c.from != From::LoadedSlot => Step::Slot,
            Step::Slot | Step::Name => {
                self.screen = if c.from == From::Menu { Screen::Main } else { Screen::Load };
                return;
            }
            Step::Look => Step::Name,
            Step::Confirm => Step::Look,
        };
    }
    fn choose_slot(&mut self, row: usize) {
        let slot = self.slots.get(row);
        if let Some(s) = slot.filter(|s| !vacant(s)) {
            let why = if s.in_use() {
                "This save is in use by another game process.".into()
            } else {
                format!("This slot holds {}. Choose an empty slot or a new one: an existing Master is never overwritten.", slot_name(s))
            };
            return self.message("Slot in use", why);
        }
        let slot = slot.map(|_| row);
        (self.creation.slot, self.creation.step, self.creation.field, self.dirty) = (slot, Step::Name, !self.pad_input, true);
    }
    /// The name is written: these rules, then the game's own through the host.
    fn name_done(&mut self) {
        self.dirty = true;
        let c = &mut self.creation;
        if let Err((problem, bad)) = c.name.check() {
            self.counters.names_refused += 1;
            return c.refuse(problem, bad);
        }
        c.problem.clear();
        if self.host.checks_names() {
            c.checking = true;
            self.question = Some(c.name.text());
        } else {
            c.step = Step::Look;
        }
    }
    /// Err: why the game refuses it, when the reason is a known one.
    fn name_checked(&mut self, now: u64, result: Result<(), Option<Problem>>) {
        let c = &mut self.creation;
        if !c.checking {
            return;
        }
        (self.now, c.checking, self.dirty) = (now, false, true);
        if self.screen != Screen::Create || c.step != Step::Name {
            return;
        }
        let Err(problem) = result else {
            c.step = Step::Look;
            return;
        };
        self.counters.names_refused += 1;
        match problem {
            Some(problem) => c.refuse(problem, None),
            None => c.problem = "The name cannot be used.".into(),
        }
    }
    fn chosen_slot(&self) -> Option<&Info> {
        self.creation.slot.and_then(|i| self.slots.get(i))
    }
    fn create_master(&mut self) {
        let name = self.creation.name.text();
        let slot = self.chosen_slot().map(|s| s.id().to_owned());
        if !self.host.creates_masters() {
            return self.message("Not available", "This build cannot create a Master from this screen.");
        }
        match self.host.create_master(slot.as_deref().unwrap_or_default(), &name, self.creation.look as u32) {
            Ok(made) => {
                self.counters.masters_created += 1;
                self.counters.slots_created += u64::from(slot.is_none());
                self.start(slot.unwrap_or(made), name, Cover::Registration);
                self.screen = Screen::Main;
            }
            Err(why) => {
                self.message("The Master was not created", why.unwrap_or_else(|| "The new save could not be prepared. Nothing was changed.".into()));
                self.refresh_slots();
            }
        }
    }
    fn press_key(&mut self) {
        let c = &mut self.creation;
        self.dirty = true;
        c.problem.clear();
        if !c.on_actions() {
            if let Some(key) = create::cell(c.page, c.row, c.column) {
                let result = c.name.insert(key.into());
                c.typed(result);
            }
            return;
        }
        match c.column {
            KEY_PAGE => c.turn_page(),
            KEY_SPACE => {
                let result = c.name.insert_space();
                c.typed(result);
            }
            KEY_DELETE => c.name.backspace(),
            KEY_DONE => self.name_done(),
            _ => {}
        }
    }
    fn press_key_at(&mut self, row: usize, column: usize) {
        (self.creation.row, self.creation.column, self.creation.field) = (row, column, false);
        self.press_key();
    }
    fn creation_move(&mut self, to: Direction) {
        let slots = self.slots.len() + 1;
        let c = &mut self.creation;
        self.dirty = true;
        match (c.step, to) {
            (Step::Slot, Direction::Up | Direction::Down) => c.slot_focus = step_in(c.slot_focus, to, slots),
            (Step::Slot, _) => {}
            (Step::Name, Direction::Left) if c.field => c.name.step(-1),
            (Step::Name, Direction::Right) if c.field => c.name.step(1),
            (Step::Name, Direction::Up) if c.field => {}
            (Step::Name, Direction::Down) if c.field => c.field = false,
            (Step::Name, _) => c.move_key(to),
            (Step::Look, Direction::Up) => c.button = 0,
            (Step::Look, Direction::Down) => c.button = LOOK_BACK,
            (Step::Look, _) => c.look ^= 1,
            (Step::Confirm, _) => c.button ^= 1,
        }
    }
    fn creation_confirm(&mut self) {
        let c = &mut self.creation;
        self.dirty = true;
        match c.step {
            _ if c.checking => {}
            Step::Slot => {
                let row = c.slot_focus;
                self.choose_slot(row);
            }
            Step::Name if c.field => self.name_done(),
            Step::Name => self.press_key(),
            Step::Look if c.button != LOOK_BACK => (c.step, c.button) = (Step::Confirm, 0),
            Step::Confirm if c.button == 0 => self.create_master(),
            Step::Look | Step::Confirm => self.creation_back(),
        }
    }
    fn cancel_start(&mut self) {
        if self.phase != Phase::Starting || self.game_running() {
            return;
        }
        self.host.session_ended();
        self.phase = Phase::Menu;
        self.counters.starts_cancelled += 1;
        self.refresh_slots();
        self.notify("Start cancelled.", 4);
    }
    fn activate_main(&mut self, item: usize) {
        if !self.main_enabled(item) {
            return;
        }
        self.dirty = true;
        match item {
            CONTINUE => self.continue_slot.into_iter().for_each(|slot| self.play(slot)),
            NEW if self.host.creates_masters() => self.enter_creation(None, From::Menu),
            NEW => self.ask(
                Dialog::New,
                "New Game",
                "A new Master save is created on this computer. The game's own first steps follow: the terms of use, then your Master's gender and name, \
                 the first summon and the battle tutorial. No card or account is needed.",
                0,
            ),
            LOAD => {
                self.screen = Screen::Load;
                self.refresh_slots();
                self.slot_focus = self.continue_slot.unwrap_or(self.slot_focus);
                self.load_button = PLAY;
            }
            SETTINGS => self.host.open_settings(),
            ABOUT => self.screen = Screen::About,
            EXIT => self.ask(Dialog::Exit, "Exit Game", "Close Project Chaldea?", 1),
            _ => {}
        }
    }
    fn answer(&mut self, button: usize) {
        self.dirty = true;
        match self.dialog.take() {
            _ if button != 0 => {} /* Cancel */
            Some(Dialog::New) => self.create_and_play(),
            Some(Dialog::Exit) => {
                self.phase = Phase::Closing;
                self.host.quit();
            }
            Some(Dialog::Delete) => {
                let Some(slot) = self.doomed.and_then(|i| self.slots.get(i)) else { return };
                if let Ok(place) = self.host.remove(slot.id()) {
                    self.counters.slots_removed += 1;
                    self.notify(format!("Save moved to {place}"), 8);
                } else {
                    self.message("Not deleted", "The save is in use or could not be moved. Nothing was changed.");
                }
                self.refresh_slots();
            }
            Some(Dialog::Message) | None => {}
        }
    }
    fn activate_load(&mut self, button: usize) {
        if button == BACK {
            (self.screen, self.dirty) = (Screen::Main, true);
            return;
        }
        let creates = self.host.creates_masters();
        match self.slots.get(self.slot_focus) {
            None if button == PLAY && creates => self.enter_creation(None, From::Load),
            None if button == PLAY => self.activate_main(NEW),
            None => {}
            /* a save without a registered Master is completed in the creation screen */
            Some(s) if button == PLAY && creates && playable(s) && s.state() != State::Registered => self.enter_creation(Some(self.slot_focus), From::LoadedSlot),
            Some(_) if button == PLAY => self.play(self.slot_focus),
            Some(s) if s.in_use() => self.message("Not deleted", "Another game process is using this save."),
            Some(s) => {
                let body = format!(
                    "Delete {}? The save is moved to the \".deleted\" folder of the profiles folder; nothing is erased and it can be put back from there.",
                    slot_name(s)
                );
                self.doomed = Some(self.slot_focus);
                self.ask(Dialog::Delete, "Delete Master", body, 1);
            }
        }
    }
    /// Everything a direction can move.
    fn focus(&self) -> [usize; 15] {
        let c = &self.creation;
        let dialog = self.dialog.map_or(0, |d| d as usize);
        #[rustfmt::skip]
        let focus = [self.screen as usize, dialog, self.dialog_focus, self.main_focus, self.slot_focus, self.load_button, c.step as usize, c.slot_focus,
            c.field.into(), c.look, c.button, c.page, c.row, c.column, c.name.cursor()];
        focus
    }
    fn navigate(&mut self, to: Direction) {
        let before = self.focus();
        if self.phase == Phase::Menu {
            self.dirty = true;
            let vertical = matches!(to, Direction::Up | Direction::Down);
            match (self.dialog, self.screen) {
                (Some(d), _) => self.dialog_focus = (self.dialog_focus + 1) % d.buttons(),
                (None, Screen::Main) if vertical => {
                    let mut item = step_in(self.main_focus, to, MAIN.len());
                    while !self.main_enabled(item) {
                        item = step_in(item, to, MAIN.len());
                    }
                    self.main_focus = item;
                }
                (None, Screen::Create) => self.creation_move(to),
                (None, Screen::Load) if vertical => self.slot_focus = step_in(self.slot_focus, to, self.slots.len() + 1),
                (None, Screen::Load) => self.load_button = step_in(self.load_button, to, LOAD_BUTTONS.len()),
                (None, Screen::Main | Screen::About) => {}
            }
        }
        if self.focus() != before {
            self.host.cue(Cue::Move);
        }
    }
    fn confirm(&mut self) {
        if self.phase != Phase::Menu {
            return;
        }
        self.host.cue(Cue::Confirm);
        self.dirty = true;
        match self.screen {
            _ if self.dialog.is_some() => self.answer(self.dialog_focus),
            Screen::Main => self.activate_main(self.main_focus),
            Screen::Load => self.activate_load(self.load_button),
            Screen::Create => self.creation_confirm(),
            Screen::About => self.screen = Screen::Main,
        }
    }
    fn back(&mut self) {
        if self.phase == Phase::Starting {
            if !self.game_running() {
                self.host.cue(Cue::Cancel);
            }
            return self.cancel_start();
        }
        if self.phase != Phase::Menu {
            return;
        }
        if self.dialog.is_some() || self.screen != Screen::Main || self.main_focus != EXIT {
            self.host.cue(Cue::Cancel);
        }
        self.dirty = true;
        match self.screen {
            _ if self.dialog.is_some() => self.dialog = None,
            Screen::Create => self.creation_back(),
            Screen::Main => self.main_focus = EXIT,
            Screen::Load | Screen::About => self.screen = Screen::Main,
        }
    }

    /* ---- the game's own course ---- */

    fn show_game(&mut self) {
        (self.phase, self.dirty) = (Phase::InGame, true);
        self.counters.sessions_started += 1;
    }
    fn progress(&mut self, selector: Option<u32>) {
        self.dirty |= selector != self.selector;
        self.selector = selector;
    }
    fn session_ready(&mut self, now: u64) {
        if self.phase == Phase::Starting && self.game_running() {
            self.now = now;
            self.show_game();
        }
    }
    /// The game's position; None: not readable this time.
    fn game(&mut self, now: u64, mode: Option<(u32, u32)>) {
        self.now = now;
        let Some((main, sub)) = mode else { return };
        let before = std::mem::replace(&mut self.game_mode, main);
        if main != before && self.visible() {
            self.dirty = true;
        }
        if main >= ATTRACT && !self.attract_seen {
            (self.attract_seen, self.dirty) = (true, true);
        }
        if main == SHUTDOWN {
            self.dirty |= self.phase != Phase::Closing;
            self.phase = Phase::Closing;
            return;
        }
        let ended = main == ATTRACT && before == GAME;
        match self.phase {
            Phase::Starting if main == GAME => {
                let since = *self.covered_since.get_or_insert(now);
                let shown = match self.cover {
                    Cover::None => true,
                    Cover::Selector => sub != SELECTOR,
                    Cover::Registration => false,
                };
                if shown || now.wrapping_sub(since) >= self.cover.longest_ns() {
                    self.show_game();
                }
            }
            /* the original gave up before the session was shown */
            Phase::Starting if ended => {
                self.counters.registrations_unfinished += 1;
                self.session_over();
                let created = self.cover == Cover::Registration;
                self.notify(if created { "The registration did not finish; the save was kept and can be completed from Load Game." } else { "The session ended before it started." }, 10);
            }
            Phase::InGame if ended => {
                self.counters.sessions_ended += 1;
                self.dialog = None;
                self.session_over();
                self.focus_start();
                self.notify(format!("Session ended. {}'s progress is saved.", self.playing_name), 8);
            }
            _ => {}
        }
    }
    fn session_over(&mut self) {
        self.host.session_ended();
        (self.phase, self.screen) = (Phase::Menu, Screen::Main);
        self.refresh_slots();
    }

    /* ---- input: true when the front end used it ---- */

    /// The name step has the input.
    fn naming(&self) -> bool {
        self.phase == Phase::Menu && self.dialog.is_none() && self.screen == Screen::Create && self.creation.step == Step::Name
    }
    fn key(&mut self, now: u64, e: HostEvent) -> bool {
        if !self.visible() {
            return false;
        }
        self.now = now;
        if self.loading {
            return true; /* nobody sees it */
        }
        let naming = self.naming();
        match e.kind {
            TYPED if naming && !self.creation.checking => self.type_character(e.code),
            KEY_DOWN => {
                self.pad_input = false;
                if !naming {
                    self.menu_key(e.code);
                } else if !self.creation.checking {
                    self.name_key(e.code);
                }
            }
            _ => {}
        }
        true
    }
    fn type_character(&mut self, code: u32) {
        let c = &mut self.creation;
        c.problem.clear();
        (self.pad_input, c.field, self.dirty) = (false, true, true);
        if code < 0x20 || code == 0x7f {
            return; /* control characters come as keys */
        }
        match c.name.insert(code) {
            Err(Refused::Character) => {
                let bad = char::from_u32(code).unwrap_or(char::REPLACEMENT_CHARACTER);
                c.refuse(Problem::Character, Some(bad));
            }
            result => c.typed(result),
        }
    }
    fn name_key(&mut self, code: u32) {
        self.dirty = true;
        let c = &mut self.creation;
        match code {
            key::BACKSPACE | key::DELETE => {
                c.problem.clear();
                if code == key::DELETE { c.name.delete() } else { c.name.backspace() }
                c.field = true;
            }
            key::HOME | key::END => {
                if code == key::HOME { c.name.home() } else { c.name.to_end() }
                c.field = true;
            }
            key::LEFT => self.creation_move(Direction::Left),
            key::RIGHT => self.creation_move(Direction::Right),
            key::UP => self.creation_move(Direction::Up),
            key::DOWN => self.creation_move(Direction::Down),
            key::TAB => c.field = !c.field,
            key::ENTER | key::KP_ENTER => self.creation_confirm(),
            key::ESCAPE => self.back(),
            _ => {}
        }
    }
    fn menu_key(&mut self, code: u32) {
        self.dirty = true;
        match code {
            key::UP | key::W => self.navigate(Direction::Up),
            key::DOWN | key::S => self.navigate(Direction::Down),
            key::LEFT | key::A => self.navigate(Direction::Left),
            key::RIGHT | key::D | key::TAB => self.navigate(Direction::Right),
            key::ENTER | key::KP_ENTER | key::SPACE => self.confirm(),
            key::ESCAPE | key::BACKSPACE => self.back(),
            key::DELETE => self.delete_key(),
            _ => {}
        }
    }
    fn delete_key(&mut self) {
        if self.phase == Phase::Menu && self.dialog.is_none() && self.screen == Screen::Load {
            self.activate_load(DELETE);
        }
    }
    fn pointer(&mut self, now: u64, e: Pointer) -> bool {
        if !self.visible() {
            return false;
        }
        self.now = now;
        if self.loading || e.kind != POINTER_DOWN || self.view.contains(&0) {
            return true;
        }
        self.pad_input = false;
        let at = e.pixel(self.view);
        /* what was drawn last is on top */
        if let Some(hit) = self.hits.iter().rev().find(|h| h.holds(at)).map(|h| h.target) {
            self.dirty = true;
            self.press(hit);
        }
        true
    }
    fn press(&mut self, target: Target) {
        let checking = self.creation.checking;
        match target {
            Target::Main(item) => {
                self.main_focus = item;
                self.activate_main(item);
            }
            Target::Slot(row) if self.slot_focus == row => self.activate_load(PLAY),
            Target::Slot(row) => self.slot_focus = row,
            Target::LoadButton(button) => {
                self.load_button = button;
                self.activate_load(button);
            }
            Target::Dialog(button) => self.answer(button),
            Target::Back => self.back(),
            Target::Close => self.screen = Screen::Main,
            Target::CancelStart => self.cancel_start(),
            Target::CreateSlot(row) if self.creation.slot_focus == row => self.choose_slot(row),
            Target::CreateSlot(row) => self.creation.slot_focus = row,
            Target::Field => self.creation.field = true,
            Target::Key(_, _) | Target::Action(_) if checking => {}
            Target::Key(row, column) => self.press_key_at(row, column),
            Target::Action(action) => self.press_key_at(create::rows(self.creation.page), action),
            Target::Look(look) => (self.creation.look, self.creation.button, self.creation.step) = (look, 0, Step::Confirm),
            Target::CreateButton(button) => {
                self.creation.button = button;
                self.creation_confirm();
            }
        }
    }
    /// The held buttons are known already, after another menu had the pad.
    fn pad_sync(&mut self, pad: &Pad) {
        self.pad_before = pad.buttons;
        self.repeat.ignore(pad.direction());
    }
    fn pad(&mut self, now: u64, pad: &Pad) {
        self.now = now;
        let pressed = pad.buttons & !std::mem::replace(&mut self.pad_before, pad.buttons);
        if !self.visible() || self.loading {
            self.repeat = Repeat::default();
            return;
        }
        if pressed != 0 {
            (self.pad_input, self.dirty) = (true, true);
        }
        let naming = self.naming() && !self.creation.checking;
        let hit = |button| pressed & button != 0;
        if hit(pad::A) {
            if naming && self.creation.field { self.creation.field = false } else { self.confirm() }
        }
        if hit(pad::B) {
            self.back();
        }
        if hit(pad::X) {
            self.delete_key();
        }
        if naming {
            let c = &mut self.creation;
            if hit(pad::X) {
                c.problem.clear();
                c.name.backspace();
            }
            if hit(pad::Y) {
                c.turn_page();
            }
            if hit(pad::LEFT_SHOULDER) {
                c.name.step(-1);
            }
            if hit(pad::RIGHT_SHOULDER) {
                c.name.step(1);
            }
        }
        /* what A opened is not moved in by the same press */
        if let Some(to) = self.repeat.step(now, pad.direction(), 120_000_000).filter(|_| !hit(pad::A)) {
            self.pad_input = true;
            self.navigate(to);
        }
    }

    /* ---- the loading screen ---- */

    fn set_loading(&mut self, active: bool, task_state: Option<u32>) {
        /* never backwards */
        self.task_state = self.task_state.max(task_state.map(|s| s.min(LAST_STATE)));
        if active != self.loading {
            (self.loading, self.dirty, self.loading_drawn) = (active, true, None);
        }
    }
    /// The segment of the bar that is at work, from 0.
    fn loading_step(&self) -> usize {
        if self.attract_seen { 3 } else { 2 }
    }
    /// For tests.
    fn describe(&self) -> String {
        let c = &self.creation;
        let name = |n: &dyn std::fmt::Debug| format!("{n:?}").to_lowercase();
        let phase = if self.phase == Phase::InGame { "in-game".into() } else { name(&self.phase) };
        let dialog = self.dialog.map_or("none".into(), |d| name(&d));
        let mut out = format!("frontend phase={phase} screen={} dialog={dialog}", name(&self.screen));
        if self.loading {
            out += &format!(" loading=step{}/4 task_state={}", self.loading_step() + 1, self.task_state.map_or(-1, i64::from));
        }
        match self.screen {
            Screen::Main if self.dialog.is_none() => out += &format!(" focus=\"{}\"", MAIN[self.main_focus]),
            Screen::Load => out += &format!(" slot={}/{} button={}", self.slot_focus, self.slots.len(), LOAD_BUTTONS[self.load_button]),
            Screen::Create => {
                let step = if c.step == Step::Look { "appearance".into() } else { name(&c.step) };
                let slot = c.slot.map_or(-1, |s| s as i64);
                out += &format!(" step={step} create_slot={slot}/{} name=\"{}\" cursor={} field={}", c.slot_focus, c.name.text(), c.name.cursor(), u8::from(c.field));
                out += &format!(" osk={}:{},{} look={} button={}", c.page, c.row, c.column, LOOKS[c.look], c.button);
                if c.checking {
                    out += " checking";
                }
                if !c.problem.is_empty() {
                    out += &format!(" problem={}", c.problem);
                }
            }
            _ => {}
        }
        if self.dialog.is_some() {
            out += &format!(" dialog_focus={}", self.dialog_focus);
        }
        let next = self.continue_slot.map_or("-", |i| self.slots[i].id());
        let playing = if self.playing_id.is_empty() { "-" } else { &self.playing_id };
        out += &format!(" slots={} continue={next} game_main={} playing={playing}", self.slots.len(), self.game_mode);
        if !self.notice.is_empty() {
            out += &format!(" notice=\"{}\"", self.notice);
        }
        out
    }
}
/// What a press can reach.
#[derive(Clone, Copy, PartialEq, Debug)]
enum Target {
    Main(usize),
    Slot(usize),
    LoadButton(usize),
    Dialog(usize),
    Back,
    /// About's button, pressed in the renderer's drawing.
    Close,
    CancelStart,
    CreateSlot(usize),
    Field,
    Key(usize, usize),
    Action(usize),
    Look(usize),
    CreateButton(usize),
}
