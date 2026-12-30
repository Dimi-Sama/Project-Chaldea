//! The front end's C interface, and its screens as data for a renderer that draws them with the game's own windows.
use super::*;
use crate::{
    engine::HostEvent,
    host_date::{self, Date},
};
use std::{
    borrow::Cow,
    cell::RefCell,
    ffi::{CStr, c_char, c_int, c_void},
    ptr::null_mut,
};

type CStatus = u32;
type Call = Option<unsafe extern "C" fn(*mut c_void)>;
const ID: usize = crate::profile_store::ID_BYTES;
/// `fgo_frontend_host`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    pub user: *mut c_void,
    pub list: Option<unsafe extern "C" fn(*mut c_void, *mut Info, u32, *mut u32) -> CStatus>,
    pub play: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut c_char, usize) -> CStatus>,
    pub create: Option<unsafe extern "C" fn(*mut c_void, *mut c_char) -> CStatus>,
    pub remove: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut c_char, usize) -> CStatus>,
    pub session_ended: Call,
    pub open_settings: Call,
    pub quit: Call,
    pub check_name: Option<unsafe extern "C" fn(*mut c_void, *const c_char)>,
    #[allow(clippy::type_complexity)]
    pub create_master: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char, u32, *mut c_char, *mut c_char, usize) -> CStatus>,
    pub ui_event: Option<unsafe extern "C" fn(*mut c_void, u32)>,
}
fn c_string(text: &str) -> std::ffi::CString {
    std::ffi::CString::new(text).unwrap_or_default()
}
/// A buffer the host writes a text into.
struct Answer<const N: usize>([u8; N]);
impl<const N: usize> Answer<N> {
    fn new() -> Self {
        Self([0; N])
    }
    fn room(&mut self) -> *mut c_char {
        self.0.as_mut_ptr().cast()
    }
    fn text(&self) -> String {
        String::from_utf8_lossy(self.0.split(|&c| c == 0).next().unwrap_or_default()).into_owned()
    }
    /// None: the host said nothing.
    fn reason(&self) -> Option<String> {
        Some(self.text()).filter(|t| !t.is_empty())
    }
}
/* SAFETY of every call below: the host's functions take its own pointer and the buffers their declarations name. None of
them calls the front end back except `check_name`, which is called when nothing here is borrowed. */
impl Host {
    pub fn has_settings(&self) -> bool {
        self.open_settings.is_some()
    }
    pub fn checks_names(&self) -> bool {
        self.check_name.is_some()
    }
    pub fn creates_masters(&self) -> bool {
        self.create_master.is_some()
    }
    pub fn list(&self, capacity: usize) -> Result<Vec<Info>, Status> {
        let list = self.list.ok_or(Status::Invalid)?;
        let mut slots: Vec<Info> = Vec::with_capacity(capacity);
        let mut count = 0;
        // SAFETY: see above; the records are plain data for which zeros are valid, and the host fills `count` of them.
        unsafe {
            slots.as_mut_ptr().write_bytes(0, capacity);
            Status::check(list(self.user, slots.as_mut_ptr(), capacity as u32, &mut count))?;
            slots.set_len(capacity.min(count as usize));
        }
        Ok(slots)
    }
    /// Err: why, for the player.
    pub fn play(&self, id: &str) -> Result<(), Option<String>> {
        let mut why = Answer::<200>::new();
        // SAFETY: see above.
        let status = self.play.map(|play| unsafe { play(self.user, c_string(id).as_ptr(), why.room(), 200) });
        if status == Some(0) { Ok(()) } else { Err(why.reason()) }
    }
    pub fn create(&self) -> Result<String, Status> {
        let mut id = Answer::<ID>::new();
        // SAFETY: see above.
        Status::check(unsafe { self.create.ok_or(Status::Invalid)?(self.user, id.room()) }).map(|()| id.text())
    }
    /// Where the save went.
    pub fn remove(&self, id: &str) -> Result<String, Status> {
        let mut place = Answer::<600>::new();
        // SAFETY: see above.
        Status::check(unsafe { self.remove.ok_or(Status::Invalid)?(self.user, c_string(id).as_ptr(), place.room(), 600) }).map(|()| place.text())
    }
    /// The slot it was made in; Err: why not.
    pub fn create_master(&self, slot: &str, name: &str, look: u32) -> Result<String, Option<String>> {
        let (mut made, mut why) = (Answer::<ID>::new(), Answer::<240>::new());
        let (slot, name) = (c_string(slot), c_string(name));
        // SAFETY: see above.
        let status = self.create_master.map(|create| unsafe { create(self.user, slot.as_ptr(), name.as_ptr(), look, made.room(), why.room(), 240) });
        if status == Some(0) { Ok(made.text()) } else { Err(why.reason()) }
    }
    fn call(&self, f: Call) {
        if let Some(f) = f {
            // SAFETY: see above.
            unsafe { f(self.user) };
        }
    }
    pub fn session_ended(&self) {
        self.call(self.session_ended);
    }
    pub fn open_settings(&self) {
        self.call(self.open_settings);
    }
    pub fn quit(&self) {
        self.call(self.quit);
    }
    pub fn cue(&self, cue: Cue) {
        if let Some(f) = self.ui_event {
            // SAFETY: see above.
            unsafe { f(self.user, cue as u32) };
        }
    }
    fn ask_name(&self, name: &str) {
        if let Some(f) = self.check_name {
            // SAFETY: see above.
            unsafe { f(self.user, c_string(name).as_ptr()) };
        }
    }
}

/// "2026-11-02 14:05" on the player's clock.
pub fn date(unix: u64) -> String {
    let Some(Date { minute, hour, day, month, year, .. }) = (unix != 0).then(|| host_date::date(unix as i64, true)).flatten() else {
        return "-".into();
    };
    format!("{:04}-{:02}-{day:02} {hour:02}:{minute:02}", year + 1900, month + 1)
}

/* ---- the screens as data ---- */

const ROWS: usize = 8;
/// `fgo_frontend_view_button_kind`.
#[derive(Clone, Copy)]
#[repr(u8)]
enum Button {
    Ok = 0,
    Cancel,
    Back,
    Exit,
    Delete,
    Play,
    Create,
}
/// `fgo_frontend_view_row`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ViewRow {
    pub label: [u8; 96],
    pub detail: [u8; 200],
    pub enabled: u8,
    pub focused: u8,
    pub selected: u8,
}
/// `fgo_frontend_view_button`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ViewButton {
    pub label: [u8; 40],
    pub kind: u8,
    pub enabled: u8,
    pub focused: u8,
}
/// `fgo_frontend_view`. All zero: hidden.
#[repr(C)]
pub struct View {
    pub screen: c_int,
    pub native: c_int,
    pub step: c_int,
    pub steps: c_int,
    pub title: [u8; 96],
    pub body: [u8; 720],
    pub row: [ViewRow; ROWS],
    pub rows: c_int,
    pub first: c_int,
    pub total: c_int,
    pub button: [ViewButton; 3],
    zero: [u8; 3],
    pub buttons: c_int,
    pub dialog: c_int,
    pub dialog_title: [u8; 96],
    pub dialog_body: [u8; 480],
    pub dialog_button: [ViewButton; 2],
    zero_dialog: [u8; 2],
    pub dialog_buttons: c_int,
    pub covered: c_int,
    pub notice: [u8; 240],
    pub hints: [u8; 200],
    pub name: [u8; create::NAME_BYTES],
    pub name_before: [u8; create::NAME_BYTES],
    pub name_help: [u8; 240],
    zero_name: [u8; 2],
    pub name_chars: c_int,
    pub field_focused: c_int,
    pub checking: c_int,
    pub problem: c_int,
    pub osk_page: c_int,
    pub osk_rows: c_int,
    pub osk_row: c_int,
    pub osk_col: c_int,
    pub osk_action: [[u8; 40]; KEY_ACTIONS.len()],
}
fn put(out: &mut [u8], text: impl Into<String>) {
    let text = cut(text.into(), out.len());
    crate::blob::put_text(out, text.as_bytes());
}
impl ViewButton {
    fn set(&mut self, label: &str, kind: Button, enabled: bool, focused: bool) {
        put(&mut self.label, label);
        (self.kind, self.enabled, self.focused) = (kind as u8, enabled.into(), focused.into());
    }
}
impl View {
    /// No more than the view holds.
    fn row(&mut self, label: impl Into<String>, detail: impl Into<String>, enabled: bool, focused: bool, selected: bool) {
        if let Some(row) = self.row.get_mut(self.rows as usize) {
            put(&mut row.label, label);
            put(&mut row.detail, detail);
            (row.enabled, row.focused, row.selected) = (enabled.into(), focused.into(), selected.into());
            self.rows += 1;
        }
    }
    fn button(&mut self, label: &str, kind: Button, enabled: bool, focused: bool) {
        self.button[self.buttons as usize].set(label, kind, enabled, focused);
        self.buttons += 1;
    }
    /// The rows to show of a list around its focus.
    fn window(&mut self, focus: usize, total: usize, visible: usize) -> std::ops::Range<usize> {
        let first = (focus + 1).saturating_sub(visible).min(total.saturating_sub(visible));
        (self.first, self.total) = (first as c_int, total as c_int);
        first..total.min(first + visible)
    }
    /// `self` is all zero.
    fn fill(&mut self, f: &Frontend) {
        if !f.visible() {
            return;
        }
        self.native = 1;
        put(&mut self.notice, f.current_notice().unwrap_or_default());
        if f.phase == Phase::Starting {
            put(&mut self.hints, f.hints(false, ""));
            self.screen = 8;
            self.covered = (f.cover != Cover::None && f.game_running()).into();
            put(&mut self.title, f.starting_title());
            let (step, steps) = (f.starting_step() + 1, draw::STARTING.len());
            let bar = "■".repeat(step) + &"□".repeat(steps - step);
            put(&mut self.body, format!("{}\n\n{bar}\n\n{}", f.starting_text(), draw::STARTING_NOTE));
            return self.button("Cancel", Button::Cancel, !f.game_running(), true);
        }
        /* what is behind a dialog shows no focus */
        let free = f.dialog.is_none();
        let naming = f.screen == Screen::Create && f.creation.step == Step::Name;
        put(&mut self.hints, if naming && !free { Frontend::name_hints(f.pad_input, "Keys") } else { f.hints(f.host.has_settings(), "Keys") });
        match f.screen {
            Screen::Main => {
                self.screen = 1;
                put(&mut self.title, "Project Chaldea");
                for (i, label) in MAIN.into_iter().enumerate() {
                    let detail = if i == CONTINUE { f.continue_detail(false) } else { String::new() };
                    self.row(label, detail, f.main_enabled(i), i == f.main_focus && free, false);
                }
                self.total = MAIN.len() as c_int;
            }
            Screen::Load => {
                self.screen = 2;
                put(&mut self.title, "Select a Master");
                for i in self.window(f.slot_focus, f.slots.len() + 1, 6) {
                    let (label, detail) = f.load_row(i);
                    self.row(label, detail, true, i == f.slot_focus && free, false);
                }
                for (i, (label, kind)) in [("Start", Button::Play), ("Delete", Button::Delete), ("Back", Button::Back)].into_iter().enumerate() {
                    self.button(label, kind, i != DELETE || f.can_delete(), f.load_button == i && free);
                }
            }
            Screen::About => {
                self.screen = 3;
                put(&mut self.title, "About");
                let root = if f.root.is_empty() { "(none)" } else { &f.root };
                put(
                    &mut self.body,
                    format!(
                        "Project Chaldea is an unofficial fan project. This build runs the original arcade game's own code through the PORTABLE runtime: its battles, \
                         Servants, story and progression are the original's.\n\nNo card reader, coin, credit or card printer is used. Masters are local saves \
                         on this computer; cards are issued digitally to the Master's collection.\n\nSaves: {root}\nPlatform: {}.  Build: {}.",
                        f.platform, f.build
                    ),
                );
                self.button("Back", Button::Back, true, true);
            }
            Screen::Create => self.fill_creation(f, free),
        }
        if let Some(dialog) = f.dialog {
            self.dialog = dialog as c_int;
            put(&mut self.dialog_title, &f.dialog_title[..]);
            put(&mut self.dialog_body, &f.dialog_body[..]);
            let (label, kind) = match dialog {
                Dialog::New => ("Yes", Button::Create),
                Dialog::Delete => ("Delete", Button::Delete),
                Dialog::Exit => ("Yes", Button::Exit),
                Dialog::Message => ("OK", Button::Ok),
            };
            self.dialog_buttons = dialog.buttons() as c_int;
            self.dialog_button[0].set(label, kind, true, f.dialog_focus == 0);
            if dialog != Dialog::Message {
                self.dialog_button[1].set("Cancel", Button::Cancel, true, f.dialog_focus == 1);
            }
        }
    }
    fn fill_creation(&mut self, f: &Frontend, free: bool) {
        let c = &f.creation;
        let step = c.step as usize;
        (self.step, self.steps, self.screen) = (step as c_int + 1, STEP_TITLES.len() as c_int, step as c_int + 4);
        put(&mut self.title, format!("New Master  ·  {}  {}", step + 1, STEP_TITLES[step]));
        match c.step {
            Step::Slot => {
                put(&mut self.body, "Choose where the new Master is saved.");
                for i in self.window(c.slot_focus, f.slots.len() + 1, 5) {
                    let (label, detail, vacant) = f.create_row(i);
                    self.row(label, detail, vacant, i == c.slot_focus && free, false);
                }
            }
            Step::Name => {
                put(&mut self.name, c.name.text());
                put(&mut self.name_before, c.name.before_cursor());
                self.name_chars = c.name.count() as c_int;
                (self.field_focused, self.checking) = ((c.field && free).into(), c.checking.into());
                self.problem = (!c.checking && !c.problem.is_empty()).into();
                let help: Cow<str> = match () {
                    () if c.checking => "Checking the name with the game…".into(),
                    () if !c.problem.is_empty() => (&c.problem[..]).into(),
                    () => format!("Up to {NAME_CHARS} characters: kana, letters (accents included), digits, spaces and common symbols.").into(),
                };
                put(&mut self.name_help, help);
                (self.osk_page, self.osk_rows) = (c.page as c_int, create::rows(c.page) as c_int);
                (self.osk_row, self.osk_col) = (if c.field || !free { -1 } else { c.row as c_int }, c.column as c_int);
                for (out, label) in self.osk_action.iter_mut().zip(KEY_ACTIONS) {
                    put(out, label);
                }
                put(&mut self.osk_action[KEY_PAGE], f.next_page_label());
            }
            Step::Look => {
                put(&mut self.body, "Choose your Master's appearance: the game's own two Masters.");
                for (i, (label, detail)) in LOOKS.into_iter().zip(LOOK_DETAILS).enumerate() {
                    self.row(label, detail, true, c.look == i && c.button == 0 && free, c.look == i);
                }
                self.total = LOOKS.len() as c_int;
                self.button("Back", Button::Back, true, c.button == LOOK_BACK && free);
            }
            Step::Confirm => {
                put(
                    &mut self.body,
                    format!(
                        "Name: {}\nAppearance: {}\nSave: {}\n\nYour Master is saved only on this computer. No card, account, online service or payment is \
                         used. The game's first summon and battle tutorial follow.",
                        c.name.text(),
                        LOOKS[c.look],
                        f.chosen_slot().map_or("a new save slot", Info::id)
                    ),
                );
                self.button("Start", Button::Create, true, c.button == 0 && free);
                self.button("Back", Button::Back, true, c.button == 1 && free);
            }
        }
    }
}
impl Frontend {
    /// A press on what the renderer drew from the view.
    fn view_pointer(&mut self, now: u64, target: c_int, index: c_int) {
        if !self.visible() {
            return;
        }
        let place = |f: &Self| (f.screen, f.dialog, f.creation.step, f.phase);
        let (focus, at) = (self.focus(), place(self));
        (self.now, self.pad_input, self.dirty) = (now, false, true);
        if let Some(target) = self.view_target(target, usize::try_from(index).unwrap_or(usize::MAX)) {
            self.press(target);
        }
        /* a press on a row that only moved the focus is a move; any other acted, unless it changed nothing */
        let (stayed, moved) = (place(self) == at, self.focus() != focus);
        if target == 0 && stayed && moved {
            self.host.cue(Cue::Move);
        } else if !stayed || moved || target != 0 {
            self.host.cue(Cue::Confirm);
        }
    }
    fn view_target(&self, target: c_int, index: usize) -> Option<Target> {
        let c = &self.creation;
        let rows = self.slots.len() + 1;
        if self.phase == Phase::Starting {
            return (target == 1 && index == 0).then_some(Target::CancelStart);
        }
        if let Some(dialog) = self.dialog {
            return (target == 2 && index < dialog.buttons()).then_some(Target::Dialog(index));
        }
        match (self.screen, target) {
            (Screen::Main, 0) if index < MAIN.len() && self.main_enabled(index) => Some(Target::Main(index)),
            (Screen::Load, 0) if index < rows => Some(Target::Slot(index)),
            (Screen::Load, 1) if index < LOAD_BUTTONS.len() => Some(Target::LoadButton(index)),
            (Screen::About, 1) => Some(Target::Close),
            (Screen::Create, _) if c.checking => None,
            (Screen::Create, _) => match (c.step, target) {
                (Step::Slot, 0) if index < rows => Some(Target::CreateSlot(index)),
                (Step::Name, 3) if index / create::COLUMNS < create::rows(c.page) => Some(Target::Key(index / create::COLUMNS, index % create::COLUMNS)),
                (Step::Name, 4) if index < KEY_ACTIONS.len() => Some(Target::Action(index)),
                (Step::Name, 5) => Some(Target::Field),
                (Step::Look, 0) if index < LOOKS.len() => Some(Target::Look(index)),
                (Step::Look, 1) => Some(Target::CreateButton(LOOK_BACK)),
                (Step::Confirm, 1) if index < 2 => Some(Target::CreateButton(index)),
                _ => None,
            },
            _ => None,
        }
    }
    /// Only ever withdrawn.
    fn withdraw_settings(&mut self) {
        (self.host.open_settings, self.dirty) = (None, true);
        if self.main_focus == SETTINGS {
            self.focus_start();
        }
    }
}

/* ---- the C interface ---- */

/// The front end behind its C handle. A call that comes in while another is at work (from a host function that must not
/// do so) finds it borrowed and does nothing.
pub struct Shared(RefCell<Frontend>);
/// `fgo_frontend_desc`.
#[repr(C)]
pub struct Desc {
    pub platform: *const c_char,
    pub build: *const c_char,
    pub profiles_root: *const c_char,
    pub host: Host,
}
/// # Safety
/// `f` is null or from `fgo_frontend_create`, on its owner's thread.
unsafe fn with<R: Default>(f: *const Shared, act: impl FnOnce(&mut Frontend) -> R) -> R {
    // SAFETY: the caller's promise.
    let Some(shared) = (unsafe { f.as_ref() }) else { return R::default() };
    let (result, question, host) = {
        let Ok(mut f) = shared.0.try_borrow_mut() else { return R::default() };
        (act(&mut f), f.question.take(), f.host)
    };
    if let Some(name) = question {
        host.ask_name(&name);
    }
    result
}
/// # Safety
/// As `with`.
unsafe fn look<R>(f: *const Shared, read: impl FnOnce(&Frontend) -> R) -> Option<R> {
    // SAFETY: the caller's promise.
    unsafe { f.as_ref() }.and_then(|f| f.0.try_borrow().ok()).map(|f| read(&f))
}

/// # Safety
/// Every function here: a front end is null or from this function, and used by its owner's thread alone; other pointers are
/// null or valid as the header says.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_create(d: *const Desc) -> *mut Shared {
    // SAFETY: the caller's promise.
    let Some(d) = (unsafe { d.as_ref() }) else { return null_mut() };
    let text = |p: *const c_char, other: &str| {
        // SAFETY: the same.
        if p.is_null() { other.to_owned() } else { unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned() }
    };
    Box::into_raw(Box::new(Shared(RefCell::new(Frontend::new(d.host, text(d.platform, "?"), text(d.build, "?"), text(d.profiles_root, ""))))))
}
/// # Safety
/// See `fgo_frontend_create`; `f` is not used afterwards.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_destroy(f: *mut Shared) {
    if !f.is_null() {
        // SAFETY: the caller's promise.
        drop(unsafe { Box::from_raw(f) });
    }
}
macro_rules! questions {
    ($($name:ident: $type:ty = $other:expr, $read:expr;)*) => {$(
        /// # Safety
        /// See `fgo_frontend_create`.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(f: *const Shared) -> $type {
            // SAFETY: the caller's promise.
            unsafe { look(f, $read) }.unwrap_or($other)
        }
    )*};
}
questions! {
    fgo_frontend_get_phase: u32 = Phase::InGame as u32, |f| f.phase as u32;
    fgo_frontend_visible: c_int = 0, |f| f.visible().into();
    fgo_frontend_wants_start: c_int = 0, |f| (f.phase == Phase::Starting).into();
    fgo_frontend_is_loading: c_int = 0, |f| f.loading.into();
    fgo_frontend_game_started: c_int = 0, |f| f.attract_seen.into();
    fgo_frontend_external: c_int = 0, |f| f.external.into();
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_get_counters(f: *const Shared, out: *mut Counters) {
    // SAFETY: the caller's promise.
    if let (Some(counters), false) = (unsafe { look(f, |f| f.counters) }, out.is_null()) {
        // SAFETY: the same.
        unsafe { out.write(counters) };
    }
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_game(f: *mut Shared, now_ns: u64, valid: u32, main_mode: u32, sub_mode: u32) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.game(now_ns, (valid != 0).then_some((main_mode, sub_mode)))) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_session_ready(f: *mut Shared, now_ns: u64) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.session_ready(now_ns)) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_progress(f: *mut Shared, selector_state: u32) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.progress((selector_state != u32::MAX).then_some(selector_state))) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_name_checked(f: *mut Shared, now_ns: u64, result: u32) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.name_checked(now_ns, if result == 0 { Ok(()) } else { Err(Problem::from_raw(result)) })) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_key(f: *mut Shared, now_ns: u64, e: *const HostEvent) -> c_int {
    // SAFETY: the caller's promise.
    unsafe { e.as_ref().is_some_and(|e| with(f, |f| f.key(now_ns, *e))).into() }
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_pointer(f: *mut Shared, now_ns: u64, e: *const Pointer) -> c_int {
    // SAFETY: the caller's promise.
    unsafe { e.as_ref().is_some_and(|e| with(f, |f| f.pointer(now_ns, *e))).into() }
}
/// None and a pad that is not connected are one at rest.
///
/// # Safety
/// `pad` is null or readable.
unsafe fn connected(pad: *const Pad) -> Pad {
    // SAFETY: the caller's promise.
    unsafe { pad.as_ref() }.copied().filter(|p| p.connected != 0).unwrap_or_default()
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_pad(f: *mut Shared, now_ns: u64, pad: *const Pad) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.pad(now_ns, &connected(pad))) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_pad_sync(f: *mut Shared, pad: *const Pad) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.pad_sync(&connected(pad))) };
}
/// # Safety
/// See `fgo_frontend_create`. The layer's pixels live until the next call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_present(f: *mut Shared, now_ns: u64, view_w: u32, view_h: u32, layer: *mut Layer) {
    if !layer.is_null() {
        // SAFETY: the caller's promise.
        unsafe { layer.write(with(f, |f| f.present(now_ns, [view_w, view_h])).unwrap_or(Layer::NONE)) };
    }
}
/// # Safety
/// See `fgo_frontend_present`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_present_bar(f: *mut Shared, now_ns: u64, view_w: u32, view_h: u32, layer: *mut Layer) {
    if !layer.is_null() {
        // SAFETY: the caller's promise.
        unsafe { layer.write(with(f, |f| f.present_bar(now_ns, [view_w, view_h])).unwrap_or(Layer::NONE)) };
    }
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_loading(f: *mut Shared, active: c_int, task_state: u32) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.set_loading(active != 0, (task_state != u32::MAX).then_some(task_state))) };
}
/// # Safety
/// See `fgo_frontend_create`; `out` is writable for `room` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_describe(f: *const Shared, out: *mut u8, room: usize) {
    if !out.is_null() && room != 0 {
        // SAFETY: the caller's promise.
        unsafe { put(std::slice::from_raw_parts_mut(out, room), look(f, Frontend::describe).unwrap_or_default()) };
    }
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_get_view(f: *const Shared, out: *mut View) {
    // SAFETY: the caller's promise; the view is plain data and all zero before it is filled.
    unsafe {
        if !out.is_null() {
            out.write_bytes(0, 1);
            look(f, |f| (*out).fill(f));
        }
    }
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_view_pointer(f: *mut Shared, now: u64, target: c_int, index: c_int) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| f.view_pointer(now, target, index)) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_set_external(f: *mut Shared, on: c_int) {
    // SAFETY: the caller's promise.
    unsafe { with(f, |f| (f.external, f.dirty) = (on != 0, true)) };
}
/// # Safety
/// See `fgo_frontend_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frontend_set_settings_available(f: *mut Shared, available: c_int) {
    if available == 0 {
        // SAFETY: the caller's promise.
        unsafe { with(f, Frontend::withdraw_settings) };
    }
}
