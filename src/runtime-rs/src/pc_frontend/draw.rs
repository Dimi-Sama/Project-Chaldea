//! The front end's own drawing, for a renderer that does not draw its screens itself.
use super::*;
use crate::ui_canvas::{Canvas, Font, Rect, rect, rgba};
use std::{f32::consts::TAU, time::Instant};

const GOLD: [u32; 4] = [232, 196, 120, 255];
const TEXT: [u32; 4] = [240, 240, 246, 255];
const DIM: [u32; 4] = [160, 166, 184, 255];
const GREY: [u32; 4] = [110, 114, 130, 255];
const DARK: [u32; 4] = [24, 18, 10, 255];
/// The launcher's seal: its gold and its blue.
const SEAL: [u32; 3] = [217, 183, 106];
const SKY: [u32; 3] = [159, 208, 255];
const TITLE: &str = "FATE/GRAND ORDER ARCADE";
pub(super) const STARTING: [&str; 5] =
    ["Loading the game's data…", "Opening your save…", "Reading your Master…", "Checking your Master…", "Entering Chaldea…"];
pub(super) const STARTING_NOTE: &str = "Your Master's save opens by itself. If a voice asks for a card, there is nothing to do.";
const HINTS_STARTING: [&str; 2] = ["Esc  Cancel", "B  Cancel"];
const HINTS_DIALOG: [&str; 2] = ["Arrows  Choose      Enter  Confirm      Esc  Cancel", "D-pad  Choose      A  Confirm      B  Cancel"];
const HINTS_CREATE: [&str; 2] = ["Arrows  Choose      Enter  Confirm      Esc  Back", "D-pad  Choose      A  Confirm      B  Back"];
const HINTS_LOAD: [&str; 2] =
    ["Up/Down  Select      Left/Right  Button      Enter  Confirm      Del  Delete      Esc  Back", "D-pad  Select      A  Confirm      X  Delete      B  Back"];
const HINTS_MAIN: [&str; 2] = ["Up/Down  Select      Enter  Confirm      Esc  Back", "D-pad  Select      A  Confirm      B  Back"];
const HINTS_SETTINGS: [&str; 2] = ["      F1  Settings", "      Start  Settings"];

fn col([r, g, b, a]: [u32; 4]) -> u32 {
    rgba(r, g, b, a)
}
fn tint([r, g, b]: [u32; 3], a: u32) -> u32 {
    rgba(r, g, b, a)
}

#[derive(Default)]
pub struct Fonts {
    title: Font<'static>,
    head: Font<'static>,
    body: Font<'static>,
    small: Font<'static>,
}
impl Fonts {
    fn new(k: f32) -> Self {
        let [title, head, body, small] = [2.5, 1.55, 1.2, 0.95].map(|n: f32| Font::new((n * k).max(0.75)));
        Self { title, head, body, small }
    }
}
pub struct Hit {
    area: Rect,
    pub target: Target,
}
impl Hit {
    pub fn holds(&self, [x, y]: [i32; 2]) -> bool {
        let a = self.area;
        x >= a.x && y >= a.y && x < a.x + a.w && y < a.y + a.h
    }
}
/// Words in lines no wider than `width`, a longer word alone in its own; at most `max` lines.
fn wrap(font: &Font, text: &str, width: i32, max: usize) -> Vec<String> {
    let mut lines: Vec<String> = Vec::new();
    for word in text.split(' ').filter(|w| !w.is_empty()) {
        match lines.last_mut() {
            Some(line) if font.width(format!("{line} {word}")) <= width => *line += &format!(" {word}"),
            _ => lines.push(word.into()),
        }
    }
    lines.truncate(max);
    lines
}

/// One drawing of the screen.
struct Painter<'a> {
    c: Canvas<'a>,
    fonts: &'a Fonts,
    k: f32,
    hits: Vec<Hit>,
    /// No row or button shows the focus: a dialog has it.
    covered: bool,
}
impl Painter<'_> {
    fn s(&self, n: f32) -> i32 {
        (n * self.k).round() as i32
    }
    /// A share of the width, up to so many units.
    fn width(&self, share: f32, most: f32) -> i32 {
        (self.c.w as f32 * share).min(most * self.k) as i32
    }
    fn down(&self, share: f32) -> i32 {
        (self.c.h as f32 * share) as i32
    }
    fn hairline(&self) -> i32 {
        if self.k >= 1.5 { 2 } else { 1 }
    }
    /// Above the footer.
    fn bottom(&self) -> i32 {
        self.c.h - self.s(48.0)
    }
    fn panel(&mut self, area: Rect, radius: f32, fill: [u32; 4], border: f32, edge: u32) {
        self.c.round(area, radius * self.k, col(fill));
        self.c.frame(area, radius * self.k, (border * self.k).max(1.0), edge);
    }
    fn hit(&mut self, area: Rect, target: Target) {
        self.hits.push(Hit { area, target });
    }
    fn button(&mut self, area: Rect, (label, detail): (&str, &str), focused: bool, enabled: bool, target: Target) {
        const ROOM: usize = 160;
        let Rect { x, y, w, h } = area;
        let fonts = self.fonts;
        let focused = focused && !self.covered;
        if focused {
            let edge = self.s(2.0);
            self.c.round(area, 8.0 * self.k, rgba(214, 172, 92, 245));
            self.c.round(rect(x + edge, y + edge, w - self.s(4.0), h / 2), 8.0 * self.k, rgba(244, 214, 150, 90));
        } else {
            self.panel(area, 8.0, [18, 22, 40, 200], 1.2, rgba(232, 196, 120, if enabled { 120 } else { 50 }));
        }
        let (line, pad) = (fonts.body.cell_h, self.s(16.0));
        let top = if detail.is_empty() { y + (h - line) / 2 } else { y + self.s(7.0) };
        let color = if focused { DARK } else if enabled { TEXT } else { GREY };
        self.c.text(&fonts.body, x + pad, top, fonts.body.fit(label.as_bytes(), w - 2 * pad, ROOM).0, col(color));
        if !detail.is_empty() {
            let detail = fonts.small.fit(detail.as_bytes(), w - 2 * pad, ROOM).0;
            self.c.text(&fonts.small, x + pad, top + line + self.s(3.0), detail, col(if focused { [60, 44, 20, 255] } else { DIM }));
        }
        if enabled {
            self.hit(area, target);
        }
    }
    /// Lines below each other from `y`; where the next one goes.
    fn lines(&mut self, font: &Font, x: i32, mut y: i32, gap: f32, lines: &[String], color: [u32; 4]) -> i32 {
        for line in lines {
            self.c.text(font, x, y, line, col(color));
            y += font.cell_h + self.s(gap);
        }
        y
    }
    /// The original's pictures stay faintly visible on the right; the bands hold the arcade's own notices and are covered.
    fn backdrop(&mut self) {
        const NIGHT: [u32; 3] = [6, 8, 20];
        let (w, h) = (self.c.w, self.c.h);
        for x in (0..w).step_by(2) {
            let t = x as f32 / w as f32;
            let a = if t < 0.40 { 238.0 } else if t > 0.80 { 168.0 } else { 238.0 - (t - 0.40) / 0.40 * 70.0 };
            self.c.fill(rect(x, 0, 2, h), tint(NIGHT, a as u32));
        }
        let (band, fade, low) = (self.down(0.20), self.down(0.06), h - self.down(0.15));
        self.c.fill(rect(0, 0, w, band), tint(NIGHT, 250));
        for y in (0..fade).step_by(2) {
            self.c.fill(rect(0, band + y, w, 2), tint(NIGHT, (250.0 * (1.0 - y as f32 / fade as f32)) as u32));
        }
        for y in (0..fade).step_by(2) {
            self.c.fill(rect(0, low - fade + y, w, 2), tint(NIGHT, (250.0 * y as f32 / fade as f32) as u32));
        }
        self.c.fill(rect(0, low, w, h - low), tint(NIGHT, 250));
        let foot = self.bottom();
        self.c.fill(rect(0, foot, w, h - foot), rgba(4, 6, 14, 170));
        self.c.fill(rect(0, foot, w, self.hairline()), rgba(232, 196, 120, 110));
    }
    fn title(&mut self, x: i32, y: i32) {
        let fonts = self.fonts;
        self.c.text_shadow(&fonts.title, x, y, TITLE, col(TEXT));
        let below = y + fonts.title.cell_h + self.s(6.0);
        self.c.text_shadow(&fonts.head, x + self.s(2.0), below, "PROJECT CHALDEA", col(GOLD));
        self.c.fill(rect(x, below + fonts.head.cell_h + self.s(10.0), fonts.title.width(TITLE), self.hairline()), rgba(232, 196, 120, 180));
    }
    /// The launcher's emblem, `d` across.
    fn emblem(&mut self, cx: f32, cy: f32, d: f32) {
        let k = self.k;
        let wide = |n: f32| (n * k).max(1.0);
        let on = |angle: f32, r: f32| [cx + angle.cos() * r, cy + angle.sin() * r];
        /* of the whole emblem's width; another order of the same product rounds differently */
        let part = |angle: f32, share: f32, side: f32| [cx + angle.cos() * d * share * side, cy + angle.sin() * d * share * side];
        let c = &mut self.c;
        c.glow(cx, cy, d * 0.50, tint(SKY, 56));
        c.ring(cx, cy, d * 0.485, wide(1.6), tint(SEAL, 150));
        c.ring(cx, cy, d * 0.425, wide(1.0), tint(SKY, 75));
        for i in 0..120 {
            let (angle, long) = (i as f32 / 120.0 * TAU, i % 5 == 0);
            let (from, thick, alpha) = if long { (0.440, 1.6, 190) } else { (0.452, 1.0, 97) };
            c.line(on(angle, d * from), on(angle, d * 0.472), wide(thick), tint(SEAL, alpha));
        }
        c.ring(cx, cy, d * 0.355, wide(1.2), tint(SKY, 97));
        c.ring(cx, cy, d * 0.300, wide(1.0), tint(SEAL, 115));
        for i in 0..12 {
            let [x, y] = part(i as f32 / 12.0 * TAU, 0.355, 1.0);
            c.disc(x, y, (d * 0.011).max(1.5), tint(SEAL, 217));
        }
        for side in [1.0, -1.0] {
            let corner = |j: u8| part(-TAU / 4.0 + f32::from(j % 3) * TAU / 3.0, 0.300, side);
            for j in 0..3 {
                c.line(corner(j), corner(j + 1), wide(1.3), tint(SKY, 128));
            }
        }
        c.ring(cx, cy, d * 0.150, wide(1.4), tint(SEAL, 178));
        c.ring(cx, cy, d * 0.115, wide(1.0), tint(SKY, 115));
        c.glow(cx, cy, d * 0.10, rgba(242, 245, 251, 235));
    }
}

impl Frontend {
    pub(super) fn hints(&self, settings: bool, keyboard: &str) -> String {
        let pick = |hints: [&str; 2]| hints[usize::from(self.pad_input)].to_owned();
        let settings = |hints| pick(hints) + if settings { HINTS_SETTINGS[usize::from(self.pad_input)] } else { "" };
        match self.screen {
            _ if self.phase == Phase::Starting => if self.game_running() { String::new() } else { pick(HINTS_STARTING) },
            _ if self.dialog.is_some() => pick(HINTS_DIALOG),
            Screen::Create if self.creation.step == Step::Name => Self::name_hints(self.pad_input, keyboard),
            Screen::Create => pick(HINTS_CREATE),
            Screen::Load => settings(HINTS_LOAD),
            Screen::Main | Screen::About => settings(HINTS_MAIN),
        }
    }
    pub(super) fn name_hints(pad: bool, keyboard: &str) -> String {
        if pad {
            return "D-pad  Key      A  Type      X  Erase      Y  Page      LB/RB  Move      B  Back".into();
        }
        format!("Type the name      Left/Right  Move      Backspace  Erase      Down  {keyboard}      Enter  Next      Esc  Back")
    }
    /// The label and detail of a row of the Load screen.
    pub(super) fn load_row(&self, row: usize) -> (String, String) {
        match self.slots.get(row) {
            None => ("+  Create a new Master".into(), "A new save; the game's own registration follows".into()),
            Some(s) => (format!("{}{}", slot_name(s), if s.in_use() { "   (in use)" } else { "" }), slot_detail(s)),
        }
    }
    /// A row of the save-slot step, and whether a Master can be created there.
    pub(super) fn create_row(&self, row: usize) -> (String, String, bool) {
        match self.slots.get(row) {
            None => ("+  New save slot".into(), "A new save on this computer".into(), true),
            Some(s) if vacant(s) => (format!("Empty save  ·  {}", s.id()), "No Master yet: the new Master is saved here".into(), true),
            Some(s) => (format!("{}  (occupied)", slot_name(s)), slot_detail(s), false),
        }
    }
    /// The Master that Continue plays.
    pub(super) fn continue_detail(&self, dated: bool) -> String {
        let Some(s) = self.continue_slot.map(|i| &self.slots[i]) else { return "No saved Master yet".into() };
        if s.state() != State::Registered {
            return format!("{}  ·  registration not finished", slot_name(s));
        }
        let when = if s.last_played() != 0 { s.last_played() } else { s.created() };
        format!("{}  ·  {}{}", slot_name(s), cards(s.cards()), if dated { format!("  ·  {}", view::date(when)) } else { String::new() })
    }
    pub(super) fn can_delete(&self) -> bool {
        self.slots.get(self.slot_focus).is_some_and(|s| !s.in_use())
    }
    pub(super) fn next_page_label(&self) -> String {
        format!("Page: {}", create::page_name((self.creation.page + 1) % create::PAGES))
    }

    fn draw_main(&self, p: &mut Painter) {
        let (x, w) = (p.s(72.0), p.width(0.34, 440.0));
        let mut y = p.down(0.36);
        for (i, label) in MAIN.into_iter().enumerate() {
            let (detail, h) = if i == CONTINUE { (self.continue_detail(true), p.s(62.0)) } else { (String::new(), p.s(46.0)) };
            p.button(rect(x, y, w, h), (label, &detail), i == self.main_focus, self.main_enabled(i), Target::Main(i));
            y += h + p.s(10.0);
        }
    }
    /// The first row to show; it moves only as far as the focus needs.
    fn draw_load(&self, p: &mut Painter) -> usize {
        let (x, w, h, step) = (p.s(72.0), p.width(0.62, 820.0), p.s(58.0), p.s(58.0) + p.s(6.0));
        let head = p.fonts.head.cell_h;
        let top = p.down(0.30);
        p.c.text_shadow(&p.fonts.head, x, top, "Select a Master", col(GOLD));
        let mut y = top + head + p.s(12.0);
        let bottom = p.bottom() - p.s(70.0);
        let rows = self.slots.len() + 1;
        let visible = ((bottom - y) / step).max(1) as usize;
        let first = self.slot_scroll.min(self.slot_focus).max((self.slot_focus + 1).saturating_sub(visible));
        for i in first..rows.min(first + visible) {
            let (name, detail) = self.load_row(i);
            /* a row that cannot be played explains itself when chosen */
            p.button(rect(x, y, w, h), (&name, &detail), i == self.slot_focus, true, Target::Slot(i));
            y += step;
        }
        if rows > visible {
            let at = (x + w + p.s(12.0), top + head + p.s(14.0));
            p.c.text(&p.fonts.small, at.0, at.1, format!("{} of {rows}", self.slot_focus + 1), col(DIM));
        }
        for (b, label) in LOAD_BUTTONS.into_iter().enumerate() {
            let area = rect(x + b as i32 * (p.s(150.0) + p.s(12.0)), bottom + p.s(18.0), p.s(150.0), p.s(42.0));
            p.button(area, (label, ""), b == self.load_button, b != DELETE || self.can_delete(), Target::LoadButton(b));
        }
        first
    }
    fn draw_about(&self, p: &mut Painter) {
        let (x, w, fonts) = (p.s(72.0), p.width(0.6, 860.0), p.fonts);
        let mut y = p.down(0.30);
        p.c.text_shadow(&fonts.head, x, y, "About", col(GOLD));
        y += fonts.head.cell_h + p.s(14.0);
        let saves = format!("Saves: {}", if self.root.is_empty() { "(none)" } else { &self.root });
        let about = format!("Platform: {}.  Build: {}.  Interface text: GNU Unifont 15.1.05 (SIL Open Font License 1.1).", self.platform, self.build);
        for (text, color) in [
            (
                "Project Chaldea is an unofficial fan project. This build runs the original arcade game's own code through the PORTABLE runtime: its battles, \
                 Servants, story and progression are the original's.",
                TEXT,
            ),
            (
                "No card reader, coin, credit or card printer is used. Masters are local saves on this computer; cards are issued digitally to the \
                 Master's collection.",
                TEXT,
            ),
            (&saves, DIM),
            (&about, TEXT),
        ] {
            y = p.lines(&fonts.body, x, y, 4.0, &wrap(&fonts.body, text, w, 8), color) + p.s(10.0);
        }
        p.covered = false; /* the only button keeps its focus under a dialog */
        p.button(rect(x, y + p.s(10.0), p.s(150.0), p.s(42.0)), ("Back", ""), true, true, Target::Back);
    }

    fn draw_creation(&self, p: &mut Painter) {
        let x = p.s(72.0);
        let w = (p.c.w as f32 - 2.0 * x as f32).min(820.0 * p.k) as i32;
        let y = p.down(0.24);
        let fonts = p.fonts;
        p.c.text_shadow(&fonts.head, x, y, "New Master", col(GOLD));
        let mut at = x + fonts.head.width("New Master") + p.s(28.0);
        let now = self.creation.step as usize;
        for (i, title) in STEP_TITLES.iter().enumerate() {
            let color = if i == now { GOLD } else if i < now { TEXT } else { DIM };
            at += p.c.text(&fonts.small, at, y + (fonts.head.cell_h - fonts.small.cell_h) / 2, format!("{}  {title}", i + 1), col(color)) + p.s(22.0);
        }
        let y = y + fonts.head.cell_h + p.s(16.0);
        match self.creation.step {
            Step::Slot => self.draw_slot_step(p, x, y, w),
            Step::Name => self.draw_name_step(p, x, y, w),
            Step::Look => self.draw_look_step(p, x, y, w),
            Step::Confirm => self.draw_confirm_step(p, x, y, w),
        }
    }
    fn draw_slot_step(&self, p: &mut Painter, x: i32, mut y: i32, w: i32) {
        let (h, step, focus) = (p.s(54.0), p.s(54.0) + p.s(6.0), self.creation.slot_focus);
        p.c.text(&p.fonts.body, x, y, "Choose where the new Master is saved.", col(TEXT));
        y += p.fonts.body.cell_h + p.s(12.0);
        let visible = ((p.bottom() - p.s(20.0) - y) / step).max(1) as usize;
        let first = (focus + 1).saturating_sub(visible);
        for i in first..(self.slots.len() + 1).min(first + visible) {
            let (name, detail, free) = self.create_row(i);
            let (area, target) = (rect(x, y, w, h), Target::CreateSlot(i));
            p.button(area, (&name, &detail), i == focus, free, target);
            if !free {
                p.hit(area, target); /* chosen: explains why it cannot be used */
            }
            y += step;
        }
    }
    fn draw_name_step(&self, p: &mut Painter, x: i32, mut y: i32, w: i32) {
        let (c, fonts) = (&self.creation, p.fonts);
        let line = fonts.head.cell_h;
        let field = rect(x, y, (w as f32).min(620.0 * p.k) as i32, line + p.s(20.0));
        p.panel(field, 8.0, [10, 12, 26, 236], if c.field { 2.0 } else { 1.2 }, if c.field { col(GOLD) } else { rgba(232, 196, 120, 110) });
        p.hit(field, Target::Field);
        let middle = |font: &Font| y + (field.h - font.cell_h) / 2;
        let left = x + p.s(14.0);
        let name = c.name.text();
        if name.is_empty() {
            p.c.text(&fonts.body, left, middle(&fonts.body), "Your Master's name", col(GREY));
        } else {
            p.c.text(&fonts.head, left, middle(&fonts.head), name, col(TEXT));
        }
        if c.field {
            let caret = left + fonts.head.width(c.name.before_cursor());
            p.c.fill(rect(caret, middle(&fonts.head), if p.k >= 1.5 { 3 } else { 2 }, line), col(GOLD));
        }
        p.c.text(&fonts.small, x + field.w + p.s(12.0), middle(&fonts.small), format!("{} / {NAME_CHARS}", c.name.count()), col(DIM));
        y += field.h + p.s(8.0);
        let (help, color): (Vec<u8>, _) = match () {
            () if c.checking => ("Checking the name with the game…".into(), GOLD),
            () if !c.problem.is_empty() => (fonts.small.fit(c.problem.as_bytes(), w, 300).0, [255, 150, 130, 255]),
            () => ("Up to 12 characters: kana, letters (accents included), digits, spaces and common symbols.".into(), DIM),
        };
        p.c.text(&fonts.small, x, y, help, col(color));
        y += fonts.small.cell_h + p.s(12.0);
        self.draw_keyboard(p, x, y, w, field.w);
    }
    /// The pages, the keys, and the actions in a row at least as wide as the name field.
    fn draw_keyboard(&self, p: &mut Painter, x: i32, mut y: i32, w: i32, field_w: i32) {
        const COLUMNS: i32 = create::COLUMNS as i32;
        const ACTIONS: i32 = KEY_ACTIONS.len() as i32;
        let (c, fonts) = (&self.creation, p.fonts);
        let mut at = x;
        for page in 0..create::PAGES {
            let (name, on) = (create::page_name(page), page == c.page);
            let tab = fonts.small.width(name) + p.s(20.0);
            if on {
                p.c.round(rect(at, y, tab, fonts.small.cell_h + p.s(8.0)), 6.0 * p.k, rgba(232, 196, 120, 60));
            }
            p.c.text(&fonts.small, at + p.s(10.0), y + p.s(4.0), name, col(if on { GOLD } else { DIM }));
            at += tab + p.s(6.0);
        }
        y += fonts.small.cell_h + p.s(14.0);
        let room = p.bottom() - p.s(14.0) - y;
        let cell = ((w as f32 / COLUMNS as f32).min(room as f32 / (create::MAX_ROWS as f32 + 1.4)) as i32).min(p.s(46.0));
        let side = cell - p.s(4.0);
        let rows = create::rows(c.page);
        for (row, column) in (0..rows).flat_map(|r| (0..create::COLUMNS).map(move |c| (r, c))) {
            let Some(key) = create::cell(c.page, row, column) else { continue };
            let area = rect(x + column as i32 * cell, y + row as i32 * cell, side, side);
            let on = !c.field && (c.row, c.column) == (row, column);
            if on {
                p.c.round(area, 6.0 * p.k, rgba(214, 172, 92, 245));
            } else {
                p.panel(area, 6.0, [18, 22, 40, 210], 1.0, rgba(232, 196, 120, 70));
            }
            let key = key.to_string();
            let at = (area.x + (side - fonts.body.width(&key)) / 2, area.y + (side - fonts.body.cell_h) / 2);
            p.c.text(&fonts.body, at.0, at.1, key, col(if on { DARK } else { TEXT }));
            p.hit(area, Target::Key(row, column));
        }
        let gap = p.s(8.0);
        let wide = ((COLUMNS * cell).max(field_w) - (ACTIONS - 1) * gap) / ACTIONS;
        for (a, label) in KEY_ACTIONS.into_iter().enumerate() {
            let label = if a == KEY_PAGE { self.next_page_label() } else { label.into() };
            let area = rect(x + a as i32 * (wide + gap), y + rows as i32 * cell + p.s(6.0), wide, p.s(40.0));
            let covered = std::mem::take(&mut p.covered); /* the keyboard shows its focus under a dialog too */
            p.button(area, (&label, ""), !c.field && c.row == rows && c.column == a, true, Target::Action(a));
            p.covered = covered;
        }
    }
    fn draw_look_step(&self, p: &mut Painter, x: i32, mut y: i32, w: i32) {
        let c = &self.creation;
        p.c.text(&p.fonts.body, x, y, "Choose your Master's appearance. It is the game's own choice of two Masters.", col(TEXT));
        y += p.fonts.body.cell_h + p.s(18.0);
        let gap = p.s(16.0);
        let (wide, h) = (((w - gap) as f32 / 2.0).min(300.0 * p.k) as i32, p.s(120.0));
        for (i, texts) in LOOKS.into_iter().zip(LOOK_DETAILS).enumerate() {
            let area = rect(x + i as i32 * (wide + gap), y, wide, h);
            p.button(area, texts, c.look == i && c.button == 0, true, Target::Look(i));
            if c.look == i {
                let (out, more) = (p.s(3.0), p.s(6.0));
                p.c.frame(rect(area.x - out, y - out, wide + more, h + more), 10.0 * p.k, (2.0 * p.k).max(1.0), col(GOLD));
            }
        }
        let area = rect(x, y + h + p.s(24.0), p.s(150.0), p.s(42.0));
        p.button(area, ("Back", ""), c.button == LOOK_BACK, true, Target::CreateButton(LOOK_BACK));
    }
    fn draw_confirm_step(&self, p: &mut Painter, x: i32, mut y: i32, w: i32) {
        let (c, fonts) = (&self.creation, p.fonts);
        let (pad, line) = (p.s(20.0), fonts.body.cell_h + p.s(8.0));
        let area = rect(x, y, (w as f32).min(620.0 * p.k) as i32, pad * 2 + 3 * line);
        p.panel(area, 10.0, [12, 14, 28, 236], 1.5, rgba(232, 196, 120, 200));
        let slot = self.chosen_slot().map_or("a new save slot", Info::id);
        for (i, (label, value)) in (0..).zip([("Name", &c.name.text()[..]), ("Appearance", LOOKS[c.look]), ("Save", slot)]) {
            let at = y + pad + i * line;
            p.c.text(&fonts.body, x + pad, at, label, col(DIM));
            p.c.text(&fonts.body, x + pad + p.s(150.0), at, value, col(if i == 0 { GOLD } else { TEXT }));
        }
        y += area.h + p.s(16.0);
        let note = "Your Master is saved only on this computer. No card, account, online service or payment is used, so the arcade's card-service terms \
                    window is not shown. The game's first summon and battle tutorial follow.";
        y = p.lines(&fonts.small, x, y, 3.0, &wrap(&fonts.small, note, area.w, 6), DIM) + p.s(16.0);
        p.button(rect(x, y, p.s(220.0), p.s(44.0)), ("Create and start", ""), c.button == 0, true, Target::CreateButton(0));
        p.button(rect(x + p.s(232.0), y, p.s(150.0), p.s(44.0)), ("Back", ""), c.button == 1, true, Target::CreateButton(1));
    }

    fn draw_dialog(&self, p: &mut Painter, dialog: Dialog) {
        let (fonts, pad) = (p.fonts, p.s(24.0));
        p.c.fill(p.c.all(), rgba(0, 0, 0, 120));
        let w = p.width(0.7, 680.0);
        let lines = wrap(&fonts.body, &self.dialog_body, w - 2 * pad, 10);
        let (button_w, button_h, gap) = (p.s(150.0), p.s(42.0), p.s(12.0));
        let h = pad + fonts.head.cell_h + p.s(14.0) + lines.len() as i32 * (fonts.body.cell_h + p.s(4.0)) + p.s(18.0) + button_h + pad;
        let (x, y) = ((p.c.w - w) / 2, (p.c.h - h) / 2);
        p.panel(rect(x, y, w, h), 12.0, [12, 14, 28, 246], 1.5, rgba(232, 196, 120, 210));
        p.c.text(&fonts.head, x + pad, y + pad, &self.dialog_title, col(GOLD));
        p.lines(&fonts.body, x + pad, y + pad + fonts.head.cell_h + p.s(14.0), 4.0, &lines, TEXT);
        let labels: &[&str] = match dialog {
            Dialog::New => &["Create", "Cancel"],
            Dialog::Delete => &["Delete", "Cancel"],
            Dialog::Exit => &["Exit", "Cancel"],
            Dialog::Message => &["OK"],
        };
        let left = x + w - pad - labels.len() as i32 * (button_w + gap) + gap;
        for (b, label) in labels.iter().enumerate() {
            let area = rect(left + b as i32 * (button_w + gap), y + h - pad - button_h, button_w, button_h);
            p.button(area, (label, ""), b == self.dialog_focus, true, Target::Dialog(b));
        }
    }
    pub(super) fn starting_title(&self) -> String {
        format!("Starting  —  {}", self.playing_name)
    }
    /// What the game does while a session starts: a step of `STARTING`, from 0.
    pub(super) fn starting_step(&self) -> usize {
        match self.selector.unwrap_or(0) {
            _ if !self.attract_seen => 0,
            _ if !self.game_running() => 1,
            0 | 1 => 2,
            2..8 => 3,
            _ => 4,
        }
    }
    pub(super) fn starting_text(&self) -> &'static str {
        STARTING[self.starting_step()]
    }
    fn draw_starting(&self, p: &mut Painter) {
        let (fonts, pad, w) = (p.fonts, p.s(24.0), p.width(0.6, 600.0));
        let (button_w, button_h, body) = (p.s(150.0), p.s(40.0), fonts.body.cell_h);
        let h = pad * 2 + fonts.head.cell_h + p.s(14.0) + 2 * (body + p.s(4.0)) + p.s(14.0) + button_h;
        let (x, y) = ((p.c.w - w) / 2, (p.c.h - h) / 2);
        p.panel(rect(x, y, w, h), 12.0, [12, 14, 28, 240], 1.5, rgba(232, 196, 120, 210));
        p.c.text(&fonts.head, x + pad, y + pad, fonts.head.fit(self.starting_title().as_bytes(), w - 2 * pad, 200).0, col(GOLD));
        let below = y + pad + fonts.head.cell_h + p.s(14.0);
        p.c.text(&fonts.body, x + pad, below, self.starting_text(), col(TEXT));
        p.c.text(&fonts.small, x + pad, below + body + p.s(8.0), STARTING_NOTE, col(DIM));
        let area = rect(x + w - pad - button_w, y + h - pad - button_h, button_w, button_h);
        p.button(area, ("Cancel", ""), false, !self.game_running(), Target::CancelStart);
    }
    fn draw_notice(&self, p: &mut Painter, notice: &str) {
        let (font, pad) = (&p.fonts.body, p.s(12.0));
        let area = rect((p.c.w - font.width(notice) - 2 * pad) / 2, p.s(24.0), font.width(notice) + 2 * pad, font.cell_h + 2 * pad);
        p.panel(area, 8.0, [20, 24, 44, 236], 1.2, rgba(232, 196, 120, 200));
        p.c.text(font, area.x + pad, area.y + pad, notice, col(TEXT));
    }
    fn draw_footer(&self, p: &mut Painter) {
        let (font, x) = (&p.fonts.small, p.s(40.0));
        let y = p.bottom() + (p.s(48.0) - font.cell_h) / 2;
        p.c.text(font, x, y, self.hints(true, "On-screen keys"), col(DIM));
        let status = format!("{}   {}", if self.attract_seen { "Game ready" } else { "Loading the game data…" }, self.platform);
        p.c.text(font, p.c.w - x - font.width(&status), y, status, col(if self.attract_seen { [150, 220, 160, 255] } else { GOLD }));
    }
    /// The first row the Load screen showed.
    fn paint(&self, p: &mut Painter) -> usize {
        let mut scroll = self.slot_scroll;
        let (x, y) = (p.s(72.0), p.down(0.10));
        let creating = self.screen == Screen::Create && self.phase == Phase::Menu;
        p.backdrop();
        if creating {
            p.c.text_shadow(&p.fonts.head, x, y, TITLE, col(TEXT));
        } else {
            p.title(x, y);
        }
        if self.phase == Phase::Starting {
            self.draw_main(p);
            p.hits.clear();
            p.c.fill(p.c.all(), rgba(0, 0, 0, 110));
            self.draw_starting(p);
        } else {
            match self.screen {
                Screen::Main => self.draw_main(p),
                Screen::Load => scroll = self.draw_load(p),
                Screen::About => self.draw_about(p),
                Screen::Create => self.draw_creation(p),
            }
            if let Some(dialog) = self.dialog {
                p.hits.clear();
                p.covered = false;
                self.draw_dialog(p, dialog);
            }
        }
        if let Some(notice) = self.current_notice() {
            self.draw_notice(p, notice);
        }
        self.draw_footer(p);
        scroll
    }
    /// Draws into the full layer with the rest of the front end readable.
    fn redraw<R>(&mut self, draw: impl FnOnce(&Self, &mut Painter) -> R) -> (R, Vec<Hit>) {
        let (mut picture, fonts) = (std::mem::take(&mut self.picture), std::mem::take(&mut self.fonts));
        let covered = self.dialog.is_some();
        let mut p = Painter { c: picture.start(self.view[0] as i32, self.view[1] as i32), fonts: &fonts, k: self.k, hits: Vec::new(), covered };
        let result = draw(self, &mut p);
        let hits = p.hits;
        (self.picture, self.fonts, self.dirty) = (picture, fonts, false);
        (result, hits)
    }

    /// The bar's place in the loading screen.
    fn bar_area(&self) -> Rect {
        let s = |n: f32| (n * self.k).round() as i32;
        rect(s(72.0), (self.view[1] as f32 * 0.62) as i32, (self.view[0] as f32 * 0.40).min(520.0 * self.k) as i32, s(10.0))
    }
    fn paint_loading(&self, p: &mut Painter) {
        let (w, h, fonts) = (p.c.w, p.c.h, p.fonts);
        const STOPS: [[f32; 3]; 3] = [[11.0, 21.0, 48.0], [6.0, 10.0, 20.0], [3.0, 6.0, 12.0]];
        for y in (0..h).step_by(2) {
            let t = y as f32 / h as f32;
            let (i, u) = if t < 0.55 { (0, t / 0.55) } else { (1, (t - 0.55) / 0.45) };
            let [r, g, b] = std::array::from_fn(|n| (STOPS[i][n] + (STOPS[i + 1][n] - STOPS[i][n]) * u) as u32);
            p.c.fill(rect(0, y, w, 2), rgba(r, g, b, 255));
        }
        p.c.fill(rect(0, p.down(0.74), w, 1), tint(SEAL, 26));
        p.emblem(w as f32 * 0.70, h as f32 * 0.50, (h as f32 * 0.88).min(w as f32 * 0.52));
        p.title(p.s(72.0), p.down(0.30));
        let bar = self.bar_area();
        let y = bar.y + bar.h + p.s(18.0);
        let step = self.loading_step();
        p.c.text(&fonts.body, bar.x, y, if step == 2 { "Loading the game data" } else { "Opening the main menu" }, col(TEXT));
        let count = format!("Step {} of 4", step + 1);
        p.c.text(&fonts.small, bar.x + bar.w - fonts.small.width(&count), y + (fonts.body.cell_h - fonts.small.cell_h) / 2, count, col(DIM));
        p.c.text(&fonts.small, p.s(40.0), h - p.s(36.0), format!("{}   {}", self.platform, self.build), rgba(111, 128, 163, 255));
    }
    /// Four segments: the data segment fills with the start-up task's state, the one at work shimmers.
    fn draw_bar(&mut self, now: u64) -> Option<Layer> {
        let s = |n: f32| (n * self.k).round() as i32;
        let (bar, edge, gap) = (self.bar_area(), s(6.0), s(6.0));
        let wide = (bar.w - 3 * gap) / 4;
        let data = if self.attract_seen { 1.0 } else { self.task_state.unwrap_or(0) as f32 / LAST_STATE as f32 };
        let step = self.loading_step();
        let phase = ((now / 1_000_000) % 1700) as f32 / 1700.0;
        let mut c = self.bar.start(bar.w + 2 * edge, bar.h + 2 * edge);
        for (i, share) in [1.0, 1.0, data, 0.0].into_iter().enumerate() {
            let x = edge + i as i32 * (wide + gap);
            let radius = bar.h as f32 * 0.5;
            c.round(rect(x, edge, wide, bar.h), radius, tint(SKY, 30));
            let filled = (wide as f32 * share + 0.5) as i32;
            if filled > 0 {
                c.round(rect(x, edge, filled.max(bar.h), bar.h), radius, tint(SEAL, 235));
            }
            if i == step {
                let (centre, spread) = (x as f32 + (phase * 1.5 - 0.25) * wide as f32, wide as f32 * 0.22);
                for px in x..x + wide {
                    let d = (px as f32 - centre) / spread;
                    let light = (-d * d).exp();
                    if light > 0.02 {
                        c.fill(rect(px, edge, 1, bar.h), rgba(242, 245, 251, (light * 120.0) as u32));
                    }
                }
            }
        }
        self.bar.at(bar.x - edge, bar.y - edge)
    }
    pub(super) fn present_bar(&mut self, now: u64, view: [u32; 2]) -> Option<Layer> {
        let shown = self.loading && self.visible() && !view.contains(&0) && view == self.view && self.picture.at(0, 0).is_some();
        if shown { self.draw_bar(now) } else { None }
    }
    /// Once per present: the picture over the whole view, or none.
    pub(super) fn present(&mut self, now: u64, view: [u32; 2]) -> Option<Layer> {
        self.now = now;
        if !self.visible() || view.contains(&0) {
            return None;
        }
        if !self.loading && !self.notice.is_empty() && now >= self.notice_until {
            self.notice.clear();
            self.dirty = true;
        }
        if self.external && !self.loading {
            self.dirty = true;
            return None;
        }
        if view != self.view {
            (self.view, self.k, self.dirty) = (view, (view[1] as f32 / 720.0).max(0.6), true);
            self.fonts = Fonts::new(self.k);
        }
        if self.loading {
            let wanted = Some((self.loading_step(), view));
            if self.dirty || self.loading_drawn != wanted {
                self.redraw(Self::paint_loading);
                self.loading_drawn = wanted;
            }
        } else if self.dirty {
            let start = Instant::now();
            (self.slot_scroll, self.hits) = self.redraw(Self::paint);
            self.counters.redraws += 1;
            self.counters.redraw_ms_max = self.counters.redraw_ms_max.max(start.elapsed().as_secs_f64() * 1000.0);
        }
        self.picture.at(0, 0)
    }
}
