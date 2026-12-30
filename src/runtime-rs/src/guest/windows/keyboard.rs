//! The screen where a Master gets a name: the field, its help, and the keyboard's pages, keys and actions, all of them texts.
use super::{
    am2d::{Game, Node},
    paint::{DIM, GOLD, Line, OFF, RED, WHITE},
    window::text,
};
use crate::{
    master_create::{NAME_CHARS, PAGE_NAMES, cell},
    pc_frontend::view::View,
};
use std::ffi::CString;

/// Around the middle of the window.
const COLUMNS: usize = 10;
const KEYS: [f32; 2] = [-405.0, -104.0];
const KEY: [f32; 2] = [90.0, 37.0];
const FIELD_Y: f32 = -246.0;
/// The pages and the actions have the same columns.
const WIDE_X: f32 = -345.0;
const WIDE: f32 = 230.0;
const PAGES: usize = PAGE_NAMES.len();
const MOST_ROWS: usize = 9;

/// What the player pressed: a target of `fgo_frontend_view_pointer` and which one.
pub enum Hit {
    Key(usize),
    Action(usize),
    Field,
}
pub struct Keyboard {
    page: usize,
    rows: usize,
    field: Line,
    count: Line,
    help: Line,
    tabs: Vec<Line>,
    keys: Vec<Line>,
    actions: Vec<Line>,
}
fn wide(i: usize) -> f32 {
    WIDE_X + WIDE * i as f32
}
fn key_place(i: usize) -> [f32; 2] {
    [KEYS[0] + KEY[0] * (i % COLUMNS) as f32, KEYS[1] + KEY[1] * (i / COLUMNS) as f32]
}
fn action_y(rows: usize) -> f32 {
    KEYS[1] + rows as f32 * KEY[1] + 12.0
}
impl Keyboard {
    fn new(g: &Game, content: &Node, v: &View) -> Self {
        let (page, rows) = (v.osk_page as usize, v.osk_rows as usize);
        g.reserve(content, (8 + PAGES + MOST_ROWS * COLUMNS) as u32);
        let line = |x, y, size, said: &std::ffi::CStr| Line::new(g, content, c"pcr_name", [x, y], size, said);
        let key = |i: usize| {
            let shown = cell(page, i / COLUMNS, i % COLUMNS).map(String::from).unwrap_or_default();
            let [x, y] = key_place(i);
            line(x, y, 0x1c, &CString::new(shown).unwrap_or_default())
        };
        Self {
            page,
            rows,
            field: line(0.0, FIELD_Y, 0x26, c""),
            count: line(470.0, FIELD_Y, 0x18, c""),
            help: line(0.0, -202.0, 0x16, c""),
            tabs: PAGE_NAMES.iter().enumerate().map(|(i, name)| line(wide(i), -158.0, 0x1a, name)).collect(),
            keys: (0..rows * COLUMNS).map(key).collect(),
            actions: (0..4).map(|i| line(wide(i), action_y(rows), 0x1c, c"")).collect(),
        }
    }
    fn lines(&self) -> impl Iterator<Item = &Line> {
        [&self.field, &self.count, &self.help].into_iter().chain(&self.tabs).chain(&self.keys).chain(&self.actions)
    }
    pub fn release(&self, g: &Game) {
        self.lines().for_each(|line| line.release(g));
    }
    /// Another page is built anew; the rest changes in place.
    pub fn show(this: &mut Option<Self>, g: &Game, content: &Node, v: &View) {
        if let Some(old) = this.take_if(|k| k.page != v.osk_page as usize) {
            /* the window stays: what is not taken out of it would go on being drawn under the new page */
            old.lines().for_each(|line| line.remove(g));
        }
        this.get_or_insert_with(|| Self::new(g, content, v)).update(g, v);
    }
    fn update(&mut self, g: &Game, v: &View) {
        let (name, focused) = (text(&v.name).to_bytes(), v.field_focused != 0);
        let shown = if !name.is_empty() {
            let (before, after) = name.split_at(text(&v.name_before).count_bytes().min(name.len()));
            [before, if focused { b"|" } else { b"" }, after].concat()
        } else {
            if focused { &b"|"[..] } else { b"Your Master's name" }.to_vec()
        };
        self.field.say(g, &CString::new(shown).unwrap_or_default());
        self.field.paint(
            g,
            if focused {
                GOLD
            } else if name.is_empty() {
                OFF
            } else {
                WHITE
            },
            1.0,
        );
        self.count.say(g, &CString::new(format!("{} / {NAME_CHARS}", v.name_chars)).unwrap_or_default());
        self.help.say(g, text(&v.name_help));
        self.help.paint(
            g,
            if v.problem != 0 {
                RED
            } else if v.checking != 0 {
                GOLD
            } else {
                DIM
            },
            1.0,
        );
        for (i, tab) in self.tabs.iter_mut().enumerate() {
            let on = i == self.page;
            tab.paint(g, if on { GOLD } else { DIM }, if on { 1.0 } else { 0.7 });
        }
        let focus = |on: bool| if on { GOLD } else { WHITE };
        let [row, column] = [v.osk_row, v.osk_col].map(|n| usize::try_from(n).unwrap_or(usize::MAX));
        for (i, key) in self.keys.iter_mut().enumerate() {
            key.paint(g, focus([row, column] == [i / COLUMNS, i % COLUMNS]), 1.0);
        }
        for (i, (action, said)) in self.actions.iter_mut().zip(&v.osk_action).enumerate() {
            action.say(g, text(said));
            action.paint(g, focus(v.osk_row == v.osk_rows && column == i), 1.0);
        }
    }
    /// `x`, `y`: from the middle of the window.
    pub fn hit(&self, x: f32, y: f32) -> Option<Hit> {
        if (y - FIELD_Y).abs() < 26.0 && x.abs() < 420.0 {
            return Some(Hit::Field);
        }
        let on = |[kx, ky]: [f32; 2], width: f32| (x - kx).abs() < width * 0.5 && (y - ky).abs() < KEY[1] * 0.5;
        let key = (0..self.keys.len()).find(|i| on(key_place(*i), KEY[0])).map(Hit::Key);
        key.or_else(|| (0..self.actions.len()).find(|i| on([wide(*i), action_y(self.rows)], WIDE)).map(Hit::Action))
    }
}
