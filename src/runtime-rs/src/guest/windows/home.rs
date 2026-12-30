//! The main menu: its list in a panel at the left edge, which stays while a page is open beside it, and the game's own title
//! picture, which goes on moving behind. Every picture is one of the game's.
//!
//! `FGO_PC_UI_HOME=0` is the menu as one window in the middle, as it was before (tests compare that one with the C++ version).
use super::{
    Art,
    am2d::{Counted, Game, Image, LOOP, Node, PLAIN, Place},
    paint::{DIM, GOLD, GOLD_DIM, INK, Line, OFF, WHITE},
    window::Entry,
};
use std::ffi::{CStr, CString};

/// The title picture against its own size, and its left edge: the space under it is for what the keys do.
const PICTURE: f32 = 0.9;
const PICTURE_X: f32 = 192.0;
/// The game's window has its frame at 315..1605 and 177..903 of its picture. Only the right edge of the panel is on the screen.
const PANEL: [f32; 2] = [0.45, 1.65];
const PANEL_AT: [f32; 2] = [-202.0, -352.0];
/// The middle of the panel's part that is seen, and of the rest of the screen.
const MIDDLE: f32 = 258.0;
const BESIDE: f32 = 1220.0;
const FIRST: f32 = 330.0;
/// What a page's window goes to the right by, from the middle of the screen.
pub const ASIDE: f32 = 262.0;

struct Row {
    label: Line,
    detail: Line,
    y: f32,
    height: f32,
}
/// What the list says, for the time in which a page is open: its view has other rows.
#[derive(Clone, PartialEq, Default)]
struct Item {
    label: CString,
    detail: CString,
    enabled: bool,
}
#[derive(Default)]
pub struct Home {
    root: Node,
    place: Place,
    back_node: Node,
    back: Image,
    picture_node: Node,
    picture_place: Place,
    picture: Image,
    panel_node: Node,
    panel_place: Place,
    panel: Image,
    frame_node: Node,
    frame_place: Place,
    frame: Image,
    titles: Vec<Line>,
    rows: Vec<Row>,
    hints: Option<Line>,
    notice: Option<Line>,
    items: Vec<Item>,
    focus: Option<usize>,
}
impl Home {
    pub fn there(&self) -> bool {
        self.root.there()
    }
    pub fn open(&mut self, g: &Game, art: &Art, priority: u32) {
        g.root(&self.root, c"pcr_home");
        g.reserve(&self.root, 24);
        g.place(&self.root, &self.place);
        g.child(&self.root, &self.back_node, c"pcr_back");
        g.image(&self.back_node, &self.back, &art.common().scene, c"bg", LOOP, true);
        g.child(&self.root, &self.picture_node, c"title");
        g.place_at(&self.picture_node, &self.picture_place, PICTURE_X, 0.0);
        g.stretch(&self.picture_place, PICTURE, PICTURE);
        g.image(&self.picture_node, &self.picture, &art.title().scene, c"title", PLAIN, true);
        g.child(&self.root, &self.panel_node, c"win");
        g.place_at(&self.panel_node, &self.panel_place, PANEL_AT[0], PANEL_AT[1]);
        g.stretch(&self.panel_place, PANEL[0], PANEL[1]);
        g.image(&self.panel_node, &self.panel, &art.window().scene, c"win", LOOP, true);
        g.child(&self.root, &self.frame_node, c"btn_sel");
        g.place(&self.frame_node, &self.frame_place);
        g.image(&self.frame_node, &self.frame, &art.window().scene, c"btn_sel", PLAIN, true);
        g.show(&self.frame_node, false);
        let line = |y, size, said: &CStr, colour| {
            let mut line = Line::new(g, &self.root, c"pcr_home_title", [MIDDLE, y], size, said);
            line.paint(g, colour, 1.0);
            line
        };
        self.titles = vec![line(128.0, 0x34, c"Project Chaldea", WHITE), line(182.0, 0x18, c"Fate/Grand Order Arcade", GOLD_DIM)];
        self.hints = Some(Line::new(g, &self.root, c"pcr_hints", [BESIDE, 1028.0], 0x18, c""));
        self.notice = Some(Line::new(g, &self.root, c"pcr_notice", [BESIDE, 60.0], 0x1c, c""));
        g.enter(&self.root, priority);
        art.count(|n| n.built += 1);
        say!(g.host, "portable.pc_ui the main menu over the game's title picture pass={}", g.pass());
    }
    /// The list itself: `rows` while it is what the player is in, else nothing.
    pub fn fill(&mut self, g: &Game, rows: Option<&[Entry]>, hints: &CStr, notice: &CStr) {
        if let Some(rows) = rows {
            let items: Vec<_> = rows.iter().map(|r| Item { label: r.label.into(), detail: r.detail.into(), enabled: r.enabled }).collect();
            let focus = rows.iter().position(|r| r.focused);
            /* a question over the menu takes the focus from the view: the place stays marked */
            self.focus = focus.or(self.focus);
            if items != self.items || self.rows.is_empty() {
                self.items = items;
                self.list(g);
            }
        }
        for (i, (row, item)) in self.rows.iter_mut().zip(&self.items).enumerate() {
            let on = self.focus == Some(i);
            row.label.paint(g, if !item.enabled { OFF } else if on { GOLD } else { WHITE }, 1.0);
            row.detail.paint(g, if on { GOLD_DIM } else { DIM }, 1.0);
        }
        let marked = self.focus.and_then(|i| self.rows.get(i));
        if let Some(row) = marked {
            g.move_to(&self.frame_place, MIDDLE, row.y);
            g.stretch(&self.frame_place, 1.46, row.height / 88.0);
        }
        g.show(&self.frame_node, marked.is_some());
        for (line, said, colour) in [(&mut self.hints, hints, INK), (&mut self.notice, notice, GOLD)] {
            if let Some(line) = line {
                line.say(g, said);
                line.paint(g, colour, 1.0);
            }
        }
    }
    fn list(&mut self, g: &Game) {
        self.release_rows(g);
        let mut top = FIRST;
        for item in &self.items {
            let two = !item.detail.is_empty();
            let height = if two { 96.0 } else { 74.0 };
            let y = top + height * 0.5;
            let line = |y, size, said: &CStr| Line::new(g, &self.root, c"pcr_home_row", [MIDDLE, y], size, said);
            let (label, detail) = (line(if two { y - 14.0 } else { y }, 0x22, &item.label), line(y + 20.0, 0x16, &item.detail));
            self.rows.push(Row { label, detail, y, height });
            top += height + 12.0;
        }
    }
    fn release_rows(&mut self, g: &Game) {
        for row in self.rows.drain(..) {
            row.label.remove(g);
            row.detail.remove(g);
        }
    }
    /// Which one of the list is there on the screen.
    pub fn row_at(&self, [x, y]: [f32; 2]) -> Option<usize> {
        let on = |row: &Row| (x - MIDDLE).abs() < 235.0 && (y - row.y).abs() < row.height * 0.5 + 6.0;
        self.rows.iter().position(on).filter(|i| self.items.get(*i).is_some_and(|item| item.enabled))
    }
    /// Under the settings only the picture stays, over the whole screen.
    pub fn show(&self, g: &Game, on: bool) {
        if !self.there() {
            return;
        }
        let (x, size) = if on { (PICTURE_X, PICTURE) } else { (0.0, 1.0) };
        g.move_to(&self.picture_place, x, 0.0);
        g.stretch(&self.picture_place, size, size);
        g.show(&self.panel_node, on);
        g.show(&self.frame_node, on && self.focus.is_some());
        let rows = self.rows.iter().flat_map(|r| [&r.label, &r.detail]);
        for line in self.titles.iter().chain(&self.hints).chain(&self.notice).chain(rows) {
            line.show(g, on);
        }
    }
    pub fn release(&mut self, g: &Game, art: &Art) {
        if !self.there() {
            return;
        }
        g.leave(&self.root);
        self.release_rows(g);
        for line in self.titles.drain(..).chain(self.hints.take()).chain(self.notice.take()) {
            line.release(g);
        }
        for (image, place, node) in [
            (&self.frame, &self.frame_place, &self.frame_node),
            (&self.panel, &self.panel_place, &self.panel_node),
            (&self.picture, &self.picture_place, &self.picture_node),
            (&self.back, &Place::default(), &self.back_node),
        ] {
            g.release(image);
            g.release(place);
            g.release(node);
        }
        g.release(&self.place);
        g.release(&self.root);
        art.count(|n| n.released += 1);
    }
}
