//! The PC's menu and the settings menu as windows of the game (contract: `src/guest/boot/executor/guest_windows.h`; how they
//! look, and why, is in `guest_windows.inc`).
//!
//! The menus keep their logic and tell what is to be shown; a press on what is drawn goes back to them. They answer with cues
//! while the windows are in use: those have cells of their own.
use super::eh::machine::Cpu;
use crate::{
    engine::Pointer,
    overlay::{Overlay, ffi as settings_menu},
    pc_frontend::view::{self as menu, Shared as FrontEnd, View},
};
use std::{
    cell::{Cell, RefCell},
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
    mem::MaybeUninit,
};

/// `fgo_windows_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    passes: unsafe extern "C" fn() -> u32,
    now: unsafe extern "C" fn() -> u64,
    call: unsafe extern "C" fn(*mut Cpu, u64, *const u64, u32, *const f32, u32) -> u64,
    layers: unsafe extern "C" fn() -> u32,
    ready: *const u32,
    overlay: *const *mut Overlay,
    frontend: *const *mut FrontEnd,
}
// SAFETY (all of them): `fgo_windows_create`'s caller promises that the host's functions can be called, and that its pointers
// lead to what the header says; an overlay or a front end is there as long as its pointer is not null.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn ready(&self) -> bool {
        unsafe { *self.ready != 0 }
    }
    fn overlay(&self) -> Option<*mut Overlay> {
        Some(unsafe { *self.overlay }).filter(|o| !o.is_null())
    }
    fn frontend(&self) -> Option<*mut FrontEnd> {
        Some(unsafe { *self.frontend }).filter(|f| !f.is_null())
    }
    fn phase(&self) -> Option<u32> {
        self.frontend().map(|f| unsafe { menu::fgo_frontend_get_phase(f) })
    }
    fn draw_elsewhere(&self, on: bool) {
        if let Some(f) = self.frontend() {
            unsafe { menu::fgo_frontend_set_external(f, on.into()) }
        }
    }
    /// The player pressed this on the PC's menu.
    fn press(&self, target: i32, index: usize) {
        if let Some(f) = self.frontend() {
            unsafe { menu::fgo_frontend_view_pointer(f, (self.now)(), target, index as i32) }
        }
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

mod am2d;
mod home;
mod keyboard;
mod paint;
mod settings;
mod trials;
mod window;
use am2d::{Game, Layout, Scene};
use settings::Settings;
use window::{Content, Press, Stage, Window, text};

/* `FGO_VIEW_*` */
const HIDDEN: i32 = 0;
const MAIN: i32 = 1;
const NAMING: i32 = 5;
const LOOKS: i32 = 6;
/* `FGO_FRONTEND_*` */
const MENU: u32 = 0;
const IN_GAME: u32 = 2;
/// Passes in which the settings wait for the game's layouts.
const PATIENCE: u32 = 300;
/// Cues that the log tells.
const TOLD: u32 = 64;

/// Set, and not empty.
fn environment(name: &str) -> Option<String> {
    std::env::var(name).ok().filter(|v| !v.is_empty())
}
/// A whole number as C writes it.
fn whole(text: &str) -> u32 {
    let text = text.trim();
    text.strip_prefix("0x").map_or_else(|| text.parse(), |hex| u32::from_str_radix(hex, 16)).unwrap_or(0)
}
/// Who draws the menus: `fgo_windows_mode`.
#[derive(Clone, Copy, PartialEq)]
enum Mode {
    Menus = 0,
    Windows = 1,
    One = 2,
    Gallery = 3,
}
impl Mode {
    fn wanted() -> Self {
        match environment("FGO_PC_UI").as_deref() {
            None | Some("am2d") => Self::Windows,
            Some("gallery") => Self::Gallery,
            Some("poc") => Self::One,
            _ => Self::Menus,
        }
    }
}

/// Layouts of the game with their pictures, and the scene that is used of each.
#[derive(Default)]
struct Set {
    name: CString,
    layout: Layout,
    scene: Scene,
}
/// For the log.
#[derive(Clone, Copy, Default)]
struct Counts {
    built: u32,
    released: u32,
    rebuilt: u32,
    presses: u32,
}
/// What the windows are made of.
struct Art {
    /// `TITLE` only with the main menu that shows it.
    sets: Vec<Set>,
    since: Option<u32>,
    ready: bool,
    /// The pictures of the buttons have English words in them.
    english: bool,
    counts: Cell<Counts>,
}
/// Words with a button of the game that says just that: its set and its picture.
const BUTTONS: [(&str, usize, &CStr); 16] = [
    ("OK", WINDOW, c"btn_ok"),
    ("Cancel", WINDOW, c"btn_cancel_yes"),
    ("Back", MAIN_MENU, c"btn_back"),
    ("Delete", WINDOW, c"btn_delete"),
    ("Continue", WINDOW, c"btn_continue"),
    ("Start", WINDOW, c"btn_start"),
    ("Yes", WINDOW, c"btn_yes"),
    ("Confirm", WINDOW, c"btn_deside"),
    ("Next", WINDOW, c"btn_next"),
    ("Proceed", WINDOW, c"btn_go"),
    ("Complete", WINDOW, c"btn_fix"),
    ("Change", WINDOW, c"btn_change"),
    ("Do It", WINDOW, c"btn_do"),
    ("Skip", WINDOW, c"btn_skip"),
    ("Later", WINDOW, c"btn_later"),
    ("Reset to Default", OPTION, c"btn_default"),
];
const COMMON: usize = 0;
const WINDOW: usize = 1;
const MAIN_MENU: usize = 2;
const GENDER: usize = 3;
const OPTION: usize = 4;
const TITLE: usize = 5;
impl Art {
    fn new(title: bool) -> Self {
        let mut sets = vec![c"SEL_CMN", c"KEY_WIN", c"SEL_MAIN_MENU", c"SEL_GENDER", c"GAM_OPTION"];
        sets.extend(title.then_some(c"ADV_CMN"));
        Self {
            sets: sets.into_iter().map(|name| Set { name: name.into(), ..Set::default() }).collect(),
            since: None,
            ready: false,
            english: std::env::var_os("FGO_LANGUAGE").is_none_or(|v| v != "ja"),
            counts: Cell::default(),
        }
    }
    fn common(&self) -> &Set {
        &self.sets[COMMON]
    }
    fn window(&self) -> &Set {
        &self.sets[WINDOW]
    }
    fn looks(&self) -> &Set {
        &self.sets[GENDER]
    }
    fn option(&self) -> &Set {
        &self.sets[OPTION]
    }
    fn title(&self) -> &Set {
        &self.sets[TITLE]
    }
    fn count(&self, one: impl FnOnce(&mut Counts)) {
        let mut counts = self.counts.get();
        one(&mut counts);
        self.counts.set(counts);
    }
    /// The scene, the picture there, and whether the word is still to be written on it.
    fn button(&self, label: &CStr) -> (&Scene, &'static CStr, bool) {
        let known = BUTTONS.iter().find(|b| self.english && b.0.as_bytes() == label.to_bytes());
        known.map_or((&self.window().scene, c"btn_sel", true), |b| (&self.sets[b.1].scene, b.2, false))
    }
    /// Asks the game for them, then waits: true when they are there.
    fn load(&mut self, g: &Game) -> bool {
        let pass = g.pass();
        if self.ready {
            return true;
        }
        let Some(since) = self.since else {
            self.sets.iter().for_each(|s| g.load(&s.layout, &s.name));
            self.since = Some(pass);
            say!(g.host, "portable.pc_ui layouts SEL_CMN, KEY_WIN and SEL_MAIN_MENU requested from the game's AET / sprite managers pass={pass}");
            return false;
        };
        self.ready = self.sets.iter().all(|s| g.loaded(&s.layout));
        if self.ready {
            self.sets.iter().for_each(|s| g.scene(&s.layout, &s.scene));
            say!(g.host, "portable.pc_ui layouts ready after {} passes", pass.wrapping_sub(since));
        }
        self.ready
    }
    fn free(&mut self, g: &Game) {
        if self.since.take().is_none() {
            return;
        }
        self.sets.iter().for_each(|s| g.free_scene(&s.scene));
        self.sets.iter().for_each(|s| g.unload(&s.layout));
        self.ready = false;
        say!(g.host, "portable.pc_ui layouts SEL_CMN / KEY_WIN / SEL_MAIN_MENU released pass={}", g.pass());
    }
}

/// A place on the game's screen, of 1920 x 1080.
type Spot = [f32; 2];
/// What the menus and the window's events change, whatever is going on.
#[derive(Default)]
struct Told {
    cue: Cell<u32>,
    external: Cell<bool>,
    /// The menu's window is there for the pointer.
    takes: Cell<bool>,
    press: Cell<Option<Spot>>,
    press_settings: Cell<Option<Spot>>,
}
/// How a test changes the look.
struct Options {
    background: CString,
    priority: u32,
    /// A panel that hides the game's start is drawn by the menu itself.
    own_cover: bool,
    silent: bool,
    /// The main menu is a list beside the pages, over the game's title picture.
    home: bool,
    look: settings::Look,
}
struct State {
    art: Art,
    home: home::Home,
    screen: Window,
    dialog: Window,
    view: Box<View>,
    settings: Settings,
    question: Window,
    /// Since when the settings wait for the layouts.
    waiting: Option<u32>,
    /// The menu's windows are hidden under the settings.
    hidden: bool,
    acts: u32,
    cues: u32,
    tried: bool,
    gallery: trials::Gallery,
}
/// `fgo_windows`
pub struct Windows {
    host: Host,
    mode: Mode,
    options: Options,
    told: Told,
    /// In use during a pass: nothing that is called from there comes back to it.
    state: RefCell<State>,
}
/// The most important cue of a pass is the one that is heard.
fn rank(cue: u32) -> u32 {
    match cue {
        ERROR => 5,
        OPEN | CLOSE => 4,
        CONFIRM | CANCEL => 3,
        CHANGE => 2,
        0 => 0,
        _ => 1,
    }
}
/* `FGO_UI_EVENT_*` */
const MOVE: u32 = 1;
const CONFIRM: u32 = 2;
const CANCEL: u32 = 3;
const OPEN: u32 = 4;
const CLOSE: u32 = 5;
const ERROR: u32 = 6;
const CHANGE: u32 = 7;
/// The sound that the game's own windows make for it.
fn sound(cue: u32) -> Option<&'static CStr> {
    Some(match cue {
        MOVE => c"sy1a",
        CHANGE | CONFIRM => c"sy1",
        CANCEL => c"sy2",
        OPEN => c"sys_win_op_01",
        CLOSE => c"sys_win_cl_01",
        ERROR => c"sys_attention_01",
        _ => return None,
    })
}
fn no_view() -> Box<View> {
    // SAFETY: the view is numbers and bytes; all zero is a hidden one.
    unsafe { Box::<View>::new_zeroed().assume_init() }
}

impl State {
    fn new(home: bool) -> Self {
        Self {
            art: Art::new(home),
            home: home::Home::default(),
            screen: Window::default(),
            dialog: Window::default(),
            view: no_view(),
            settings: Settings::default(),
            question: Window::default(),
            waiting: None,
            hidden: false,
            acts: 0,
            cues: 0,
            tried: false,
            gallery: trials::Gallery::default(),
        }
    }
    /// The PC's menu.
    fn menu(&mut self, g: &Game, options: &Options, told: &Told) {
        let Self { art, home, screen, dialog, view: v, .. } = self;
        let v = &**v;
        let own_cover = v.covered != 0 && options.own_cover;
        let external = |on: bool| {
            told.external.set(on);
            g.host.draw_elsewhere(on);
        };
        if v.screen != HIDDEN && v.native != 0 && !own_cover && g.host.ready() && art.load(g) {
            let asked = v.dialog != 0;
            let rows: Vec<_> = v.row[..v.rows as usize].iter().map(Into::into).collect();
            let hints = if asked { c"" } else { text(&v.hints) };
            if options.home {
                if !home.there() {
                    home.open(g, art, options.priority.saturating_sub(3));
                }
                home.fill(g, (v.screen == MAIN).then_some(&rows), hints, text(&v.notice));
            }
            let page = !options.home || v.screen != MAIN;
            if !page {
                screen.close(g);
            } else if screen.stage.gone() {
                screen.release(g, art);
                let under = if options.priority > 2 { options.priority - 2 } else { options.priority };
                if options.home {
                    screen.open_aside(g, art, c"pcr_screen", under, home::ASIDE);
                } else {
                    screen.open(g, art, c"pcr_screen", under, Some(&options.background));
                }
            }
            let content = Content {
                title: text(&v.title),
                body: text(&v.body),
                looks: v.screen == LOOKS && rows.len() == 2,
                rows,
                buttons: v.button[..v.buttons as usize].iter().map(Into::into).collect(),
                hints: if options.home { c"" } else { hints },
                notice: if options.home { c"" } else { text(&v.notice) },
            };
            if page {
                screen.fill(g, art, &content);
            }
            if v.screen == NAMING {
                keyboard::Keyboard::show(&mut screen.keyboard, g, &screen.content, v);
            } else {
                screen.release_keyboard(g);
            }
            if asked {
                if dialog.stage.gone() {
                    dialog.release(g, art);
                    dialog.open(g, art, c"pcr_dialog", options.priority, None);
                }
                let content = Content {
                    title: text(&v.dialog_title),
                    body: text(&v.dialog_body),
                    rows: Vec::new(),
                    buttons: v.dialog_button[..v.dialog_buttons as usize].iter().map(Into::into).collect(),
                    hints: text(&v.hints),
                    notice: c"",
                    looks: false,
                };
                dialog.fill(g, art, &content);
            } else {
                dialog.close(g);
            }
            if !told.external.get() {
                external(true);
                say!(g.host, "portable.pc_ui the PC screens are drawn by the game's am2d windows from now on pass={}", g.pass());
            }
            return;
        }
        if v.native == 0 && v.screen != HIDDEN {
            // The menu draws this screen itself: the windows go at once.
            dialog.release(g, art);
            screen.release(g, art);
            home.release(g, art);
        } else {
            dialog.close(g);
            screen.close(g);
            if screen.stage == Stage::Closed {
                home.release(g, art);
            }
        }
        if own_cover && told.external.get() {
            external(false);
        }
        let closed = [screen.stage, dialog.stage, self.settings.stage, self.question.stage].iter().all(|s| *s == Stage::Closed) && !home.there();
        // SAFETY: the overlay is there.
        let settings_open = || g.host.overlay().is_some_and(|o| unsafe { settings_menu::fgo_overlay_menu_open(o) } != 0);
        if v.screen == HIDDEN && closed && art.ready && g.host.phase() == Some(IN_GAME) && !settings_open() {
            art.free(g);
        }
    }
    /// A press on a button or a row of the PC's menu.
    fn hit(&self, g: &Game, [x, y]: Spot) {
        let v = &self.view;
        if v.screen == MAIN && v.dialog == 0 && self.home.there() {
            if let Some(i) = self.home.row_at([x, y]) {
                self.art.count(|n| n.presses += 1);
                say!(g.host, "portable.pc_ui pointer on row {i} of the main menu ({x:.0},{y:.0}) pass={}", g.pass());
                g.host.press(0, i);
            }
            return;
        }
        let asked = v.dialog != 0 && self.dialog.stage == Stage::Shown;
        let w = if asked { &self.dialog } else { &self.screen };
        if w.stage != Stage::Shown {
            return;
        }
        let pass = g.pass();
        let press = |target, index| {
            self.art.count(|n| n.presses += 1);
            g.host.press(target, index);
        };
        let near = |dx: f32, dy: f32, half: [f32; 2]| dx.abs() <= half[0] && dy.abs() <= half[1];
        let buttons = if asked { v.dialog_buttons } else { v.buttons };
        if let Some(i) = w.button_at(g, [x, y], |dx, dy| near(dx, dy, [150.0, 36.0])).filter(|i| (*i as i32) < buttons) {
            say!(g.host, "portable.pc_ui pointer on button {i} ({x:.0},{y:.0}) pass={pass}");
            return press(if asked { 2 } else { 1 }, i);
        }
        if asked {
            return;
        }
        if v.screen == NAMING
            && let Some(keyboard) = &w.keyboard
            && let Some([cx, cy]) = g.position(am2d::Counted::get(&w.content))
            && let Some(hit) = keyboard.hit(x - cx, y - cy)
        {
            match hit {
                keyboard::Hit::Key(i) => press(3, i),
                keyboard::Hit::Action(i) => press(4, i),
                keyboard::Hit::Field => press(5, 0),
            }
            return say!(g.host, "portable.pc_ui pointer on the name keyboard ({x:.0},{y:.0}) pass={pass}");
        }
        for (i, row) in w.rows.iter().enumerate().take(v.rows as usize) {
            use am2d::Counted;
            let Some([cx, cy]) = g.position(row.node.get()) else { continue };
            // The label is above the middle of a row with two lines.
            let cy = cy + if row.detail_node.there() { 12.0 } else { 0.0 };
            if near(x - cx, y - cy, [if row.image.there() { 200.0 } else { 440.0 }, row.height * 0.5]) {
                let i = v.first as usize + i;
                say!(g.host, "portable.pc_ui pointer on row {i} ({x:.0},{y:.0}) pass={pass}");
                return press(0, i);
            }
        }
    }
    /// The settings menu, above the PC's menu or the game.
    fn settings(&mut self, g: &Game, look: &settings::Look, pressed: Option<Spot>) {
        let Self { art, home, screen, dialog, settings: w, question, .. } = self;
        let mut shown = None;
        if let Some(overlay) = g.host.overlay() {
            // SAFETY: the overlay is there; the view is filled whole.
            unsafe {
                if settings_menu::fgo_overlay_menu_external(overlay) != 0 {
                    let mut view = MaybeUninit::<settings_menu::View>::uninit();
                    settings_menu::fgo_overlay_get_menu_view(overlay, view.as_mut_ptr());
                    shown = Some((overlay, view.assume_init())).filter(|(_, v)| v.open != 0);
                }
            }
        }
        if let Some((overlay, v)) = &shown {
            if art.load(g) {
                self.waiting = None;
                if w.stage.gone() {
                    w.release(g, art);
                    w.open(g, art);
                }
                w.fill(g, art, look, v);
                // One sees through this window. Every pass: a rebuilt line of the menu under it is hidden too.
                [&*screen, dialog].iter().for_each(|w| w.show(g, false));
                home.show(g, false);
                self.hidden = true;
                if v.confirm != 0 {
                    if question.stage.gone() {
                        question.release(g, art);
                        question.open(g, art, c"pcr_settings_confirm", settings::PRIORITY, None);
                    }
                    let press = |label, kind, focused| Press { label, kind, enabled: true, focused };
                    let content = Content {
                        title: text(&v.confirm_title),
                        body: text(&v.confirm_body),
                        rows: Vec::new(),
                        buttons: vec![press(c"Yes", 0, true), press(c"Cancel", 1, false)],
                        hints: if v.pad_input != 0 { c"A  Yes      B  Cancel" } else { c"Enter  Yes      Esc  Cancel" },
                        notice: c"",
                        looks: false,
                    };
                    question.fill(g, art, &content);
                } else {
                    question.close(g);
                }
            } else if g.pass().wrapping_sub(*self.waiting.get_or_insert(g.pass())) > PATIENCE {
                self.waiting = None;
                // SAFETY: the overlay is there, and see `Host`.
                unsafe {
                    if (g.host.layers)() != 0 {
                        settings_menu::fgo_overlay_set_menu_external(*overlay, 0);
                        say!(g.host, "portable.pc_ui settings: the game's layouts are not ready; the overlay draws the menu this time");
                    } else {
                        settings_menu::fgo_overlay_close_menu(*overlay);
                        say!(g.host, "portable.pc_ui settings: the game's layouts are not ready and this backend has no overlay: the menu closed");
                    }
                }
            }
        } else {
            self.waiting = None;
            question.close(g);
            w.close(g);
            if std::mem::take(&mut self.hidden) {
                [&*screen, dialog].iter().for_each(|w| w.show(g, true));
                home.show(g, true);
            }
            // The next opening is the game's window again.
            if let Some(o) = g.host.overlay() {
                // SAFETY: the overlay is there.
                unsafe {
                    if settings_menu::fgo_overlay_menu_open(o) == 0 && settings_menu::fgo_overlay_menu_external(o) == 0 {
                        settings_menu::fgo_overlay_set_menu_external(o, 1);
                    }
                }
            }
        }
        w.animate(g, art);
        question.animate(g, art, "settings confirmation");
        let (Some((overlay, v)), Some([x, y])) = (&shown, pressed) else { return };
        let act = if v.confirm != 0 { settings::answer(g, question, [x, y]) } else { w.hit(g, look, v, [x, y]) };
        if let Some(settings::Act { action, index, by, what }) = act {
            self.acts += 1;
            art.count(|n| n.presses += 1);
            // SAFETY: the overlay is there.
            unsafe { settings_menu::fgo_overlay_menu_action(*overlay, action, index as i32, by) };
            say!(g.host, "portable.pc_ui settings pointer {what} {index} dir {by} ({x:.0},{y:.0}) pass={}", g.pass());
        }
    }
    fn cue(&mut self, g: &Game, options: &Options, cue: u32) {
        if let Some(name) = sound(cue).filter(|_| !options.silent) {
            g.sound(name);
            self.cues += 1;
            if self.cues <= TOLD {
                say!(g.host, "portable.pc_ui cue {} (event {cue}) pass={}", name.to_string_lossy(), g.pass());
            }
        }
    }
    fn shutdown(&mut self, g: &Game) {
        self.gallery.shutdown(g);
        let Self { art, settings, .. } = self;
        self.question.release(g, art);
        settings.release(g, art);
        if settings.built != 0 {
            say!(
                g.host,
                "portable.pc_ui settings at shutdown: windows built {}, released {}, pointer actions {}, cues played {}",
                settings.built,
                settings.released,
                self.acts,
                self.cues
            );
        }
        self.dialog.release(g, art);
        self.screen.release(g, art);
        self.home.release(g, art);
        art.free(g);
        let Counts { built, released, rebuilt, presses } = art.counts.get();
        if built != 0 {
            say!(g.host, "portable.pc_ui at shutdown: windows built {built}, released {released}, contents rebuilt {rebuilt}, pointer actions {presses}");
        }
    }
}
impl Windows {
    fn new(host: Host) -> Self {
        let options = Options {
            background: std::env::var("FGO_PC_UI_BG").ok().and_then(|v| CString::new(v).ok()).unwrap_or(c"bg".into()),
            priority: std::env::var("FGO_PC_UI_LAYER").map_or(settings::PRIORITY, |v| whole(&v)),
            own_cover: environment("FGO_PC_UI_COVER").as_deref() == Some("overlay"),
            silent: environment("FGO_PC_UI_SOUND").as_deref() == Some("0"),
            home: environment("FGO_PC_UI_HOME").as_deref() != Some("0"),
            look: settings::Look::new(),
        };
        let state = RefCell::new(State::new(options.home));
        Self { host, mode: Mode::wanted(), options, told: Told::default(), state }
    }
    fn event(&self, cue: u32) {
        if rank(cue) >= rank(self.told.cue.get()) {
            self.told.cue.set(cue);
        }
    }
    fn pointer(&self, settings: bool, e: &Pointer) -> bool {
        const DOWN: u32 = 1;
        if self.mode != Mode::Windows || !(settings || self.told.external.get() && self.told.takes.get()) {
            return false;
        }
        if e.kind == DOWN {
            let press = Some([f32::from(e.x) / 65535.0 * 1919.0, f32::from(e.y) / 65535.0 * 1079.0]);
            if settings { &self.told.press_settings } else { &self.told.press }.set(press);
        }
        true
    }
    fn pass(&self, g: &Game) {
        let state = &mut *self.state.borrow_mut();
        let over_menu = || self.host.phase() == Some(MENU) && self.host.ready();
        match self.mode {
            Mode::Menus => return,
            Mode::Gallery => return state.gallery.pass(g, over_menu()),
            Mode::One => {
                if !state.tried && over_menu() && state.art.load(g) {
                    state.tried = true;
                    trials::window(g, &state.art, &mut state.dialog);
                }
                return state.dialog.animate(g, &state.art, "poc");
            }
            Mode::Windows => {}
        }
        let Some(frontend) = self.host.frontend() else { return };
        // SAFETY: the front end is there, and the view this module's own.
        unsafe { menu::fgo_frontend_get_view(frontend, &mut *state.view) };
        state.menu(g, &self.options, &self.told);
        state.screen.animate(g, &state.art, "screen");
        state.dialog.animate(g, &state.art, "dialog");
        if let Some(at) = self.told.press.take() {
            state.hit(g, at);
        }
        state.settings(g, &self.options.look, self.told.press_settings.take());
        state.cue(g, &self.options, self.told.cue.take());
        self.told.takes.set(state.view.native != 0 && (state.screen.stage == Stage::Shown || state.home.there()));
    }
}

mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    extern "C" fn fgo_windows_mode() -> u32 {
        Mode::wanted() as u32
    }
    /// # Safety
    /// Every function here: the windows are null or from `fgo_windows_create`, and used by the game's main thread alone. The
    /// host is null or keeps the header's promises as long as they.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_create(host: *const Host) -> *mut Windows {
        // SAFETY: the caller's promise.
        unsafe { host.as_ref() }.map_or(std::ptr::null_mut(), |host| Box::into_raw(Box::new(Windows::new(*host))))
    }
    /// # Safety
    /// See `fgo_windows_create`; not used afterwards.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_destroy(w: *mut Windows) {
        if !w.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(w) });
        }
    }
    /// # Safety
    /// See `fgo_windows_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_event(w: *const Windows, event: u32) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { w.as_ref() } {
            w.event(event);
        }
    }
    /// # Safety
    /// See `fgo_windows_create`; the event is valid.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_pointer(w: *const Windows, settings: u32, e: *const Pointer) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref().is_some_and(|w| w.pointer(settings != 0, &*e)) }.into()
    }
    /// # Safety
    /// See `fgo_windows_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_external(w: *const Windows) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref() }.is_some_and(|w| w.told.external.get()).into()
    }
    /// # Safety
    /// See `fgo_windows_create`; `cpu` holds the registers of the game's main thread, which may be called now.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_pass(w: *const Windows, cpu: *mut Cpu) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { w.as_ref() } {
            w.pass(&unsafe { Game::new(&w.host, cpu) });
        }
    }
    /// # Safety
    /// See `fgo_windows_pass`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_windows_shutdown(w: *const Windows, cpu: *mut Cpu) {
        // SAFETY: the caller's promise.
        let Some(w) = (unsafe { w.as_ref() }) else { return };
        // A pass that was broken off in the middle left things that nothing can be told about.
        if let Ok(mut state) = w.state.try_borrow_mut() {
            state.shutdown(&unsafe { Game::new(&w.host, cpu) });
            w.told.takes.set(false);
        }
    }
}
