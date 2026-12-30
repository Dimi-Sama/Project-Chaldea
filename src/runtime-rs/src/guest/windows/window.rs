//! One of the PC menu's windows: the game's window with a title, a text, rows and buttons, over a background or a dimmer.
use super::{
    Art,
    am2d::{CENTRED, Counted, Follow, Game, IN, Image, LOOP, NONE, Node, OFF, ON, OUT, PLAIN, Place, Text},
    keyboard::Keyboard,
    paint::{DIM, GOLD, GOLD_DIM, INK, OFF as GREY, WHITE},
};
use crate::pc_frontend::view::{ViewButton, ViewRow};
use std::ffi::{CStr, CString};

/// Where a window's life is.
#[derive(Clone, Copy, PartialEq, Default)]
pub enum Stage {
    #[default]
    Closed,
    Opening,
    Shown,
    Closing,
}
impl Stage {
    pub fn gone(self) -> bool {
        matches!(self, Self::Closed | Self::Closing)
    }
    pub fn up(self) -> bool {
        matches!(self, Self::Opening | Self::Shown)
    }
}
/// An animation that never tells its end is taken as ended after so many passes.
pub const PATIENCE: u32 = 90;

/// Up to the NUL of a buffer.
pub fn text(bytes: &[u8]) -> &CStr {
    CStr::from_bytes_until_nul(bytes).unwrap_or_default()
}
pub struct Entry<'a> {
    pub label: &'a CStr,
    pub detail: &'a CStr,
    pub enabled: bool,
    pub focused: bool,
    pub selected: bool,
}
impl<'a> From<&'a ViewRow> for Entry<'a> {
    fn from(r: &'a ViewRow) -> Self {
        Self { label: text(&r.label), detail: text(&r.detail), enabled: r.enabled != 0, focused: r.focused != 0, selected: r.selected != 0 }
    }
}
pub struct Press<'a> {
    pub label: &'a CStr,
    pub kind: u8,
    pub enabled: bool,
    pub focused: bool,
}
impl<'a> From<&'a ViewButton> for Press<'a> {
    fn from(b: &'a ViewButton) -> Self {
        Self { label: text(&b.label), kind: b.kind, enabled: b.enabled != 0, focused: b.focused != 0 }
    }
}
/// What a window shows.
pub struct Content<'a> {
    pub title: &'a CStr,
    pub body: &'a CStr,
    pub rows: Vec<Entry<'a>>,
    pub buttons: Vec<Press<'a>>,
    pub hints: &'a CStr,
    pub notice: &'a CStr,
    /// The two rows are the game's own pictures of a Master.
    pub looks: bool,
}
impl Content<'_> {
    /// What it is built from: the rest is changed in place.
    fn shape(&self) -> Vec<u8> {
        let mut shape = vec![u8::from(self.looks)];
        let mut part = |mark: u8, text: &CStr| {
            shape.push(mark);
            shape.extend(text.to_bytes_with_nul());
        };
        part(0, self.title);
        part(0, self.body);
        for r in &self.rows {
            part(1, r.label);
            part(1, r.detail);
        }
        for b in &self.buttons {
            part(2 + b.kind, b.label);
        }
        part(0, self.hints);
        part(0, self.notice);
        shape
    }
}
/// Lines of at most so many characters, broken at spaces; the text's own line breaks stay.
fn wrap(text: &CStr, columns: usize) -> CString {
    let mut out = Vec::new();
    for (i, line) in text.to_bytes().split(|c| *c == b'\n').enumerate() {
        if i > 0 {
            out.push(b'\n');
        }
        let (mut column, mut words) = (0, line.split(|c| *c == b' ').peekable());
        while let Some(word) = words.next() {
            let chars = word.iter().filter(|c| **c & 0xc0 != 0x80).count();
            if column > 0 && column + chars > columns {
                out.push(b'\n');
                column = 0;
            }
            out.extend(word);
            column += chars;
            if words.peek().is_some() && column > 0 && column < columns {
                out.push(b' ');
                column += 1;
            }
        }
    }
    CString::new(out).unwrap_or_default()
}

#[derive(Default)]
pub struct Row {
    pub node: Node,
    place: Place,
    text: Text,
    pub detail_node: Node,
    detail_place: Place,
    detail: Text,
    pub image: Image,
    y: f32,
    pub height: f32,
    state: u32,
}
/// A button is the game's own picture of that word, or its selection frame with the word in it.
#[derive(Default)]
pub struct Button {
    pub node: Node,
    place: Place,
    pub image: Image,
    label_node: Node,
    label_place: Place,
    label: Text,
    state: u32,
    written: bool,
}
impl Button {
    /// `node` is its own, and empty.
    pub fn build(&self, g: &Game, art: &Art, parent: &Node, label: &CStr, x: f32, y: f32) -> (u32, bool) {
        let (scene, name, written) = art.button(label);
        let state = if written { PLAIN } else { OFF };
        g.child(parent, &self.node, name);
        g.place_at(&self.node, &self.place, x, y);
        g.image(&self.node, &self.image, scene, name, state, written);
        if written {
            g.reserve(&self.node, 1);
            g.child(&self.node, &self.label_node, c"pcr_button_label");
            g.place(&self.label_node, &self.label_place);
            g.text(&self.label_node, &self.label, 0x1e, label, CENTRED);
        }
        (state, written)
    }
    pub fn new(g: &Game, art: &Art, parent: &Node, label: &CStr, x: f32, y: f32) -> Self {
        let mut button = Self::default();
        (button.state, button.written) = button.build(g, art, parent, label, x, y);
        button
    }
    /// The frame stays as it is: the word tells the focus.
    pub fn update(&mut self, g: &Game, enabled: bool, focused: bool) {
        if self.written {
            return g.paint(
                &self.label,
                if !enabled {
                    GREY
                } else if focused {
                    GOLD
                } else {
                    WHITE
                },
                1.0,
            );
        }
        let state = if !enabled {
            NONE
        } else if focused {
            ON
        } else {
            OFF
        };
        if self.image.there() && self.state != state {
            g.turn(&self.image, state);
            self.state = state;
        }
    }
    pub fn release_parts(&self, g: &Game) {
        g.release(&self.image);
        g.release(&self.place);
        g.release(&self.label);
        g.release(&self.label_place);
    }
    pub fn release_label(&self, g: &Game) {
        g.release(&self.label_node);
    }
}

/// `count` things in a row around the middle, this one's place.
pub fn spread(i: usize, count: usize, step: f32) -> f32 {
    (i as f32 - (count as f32 - 1.0) * 0.5) * step
}

#[derive(Default)]
pub struct Window {
    pub stage: Stage,
    since: u32,
    root: Node,
    place: Place,
    /// Its own, for a window that is not in the middle.
    aside: Place,
    beside: bool,
    back_node: Node,
    back: Image,
    pub dimmer_node: Node,
    dimmer: Image,
    pub node: Node,
    image: Image,
    title_node: Node,
    title_follow: Follow,
    title: Text,
    pub content: Node,
    content_follow: Follow,
    body_node: Node,
    body_place: Place,
    body: Text,
    /// The game's selection frame, which lies on the focused row.
    frame_node: Node,
    frame_place: Place,
    frame: Image,
    framed: bool,
    pub rows: Vec<Row>,
    buttons_node: Node,
    buttons_follow: Follow,
    pub buttons: Vec<Button>,
    pub hints_node: Node,
    hints_place: Place,
    hints: Text,
    pub notice_node: Node,
    notice_place: Place,
    notice: Text,
    pub keyboard: Option<Keyboard>,
    shape: Vec<u8>,
}
const LOOKS: [&CStr; 2] = [c"btn_male", c"btn_female"];
impl Window {
    /// A page beside the main menu's list, which has the background.
    pub fn open_aside(&mut self, g: &Game, art: &Art, name: &CStr, priority: u32, x: f32) {
        self.open(g, art, name, priority, Some(c"none"));
        self.beside = true;
        g.place_at(&self.node, &self.aside, x, 0.0);
    }
    /// `background`: a picture that hides what is behind it; without one, that is dimmed.
    pub fn open(&mut self, g: &Game, art: &Art, name: &CStr, priority: u32, background: Option<&CStr>) {
        g.root(&self.root, name);
        g.reserve(&self.root, 5);
        g.place(&self.root, &self.place);
        match background {
            Some(picture) if !matches!(picture.to_bytes(), b"" | b"none") => {
                g.child(&self.root, &self.back_node, c"pcr_back");
                g.image(&self.back_node, &self.back, &art.common().scene, picture, LOOP, true);
            }
            Some(_) => {}
            None => {
                g.child(&self.root, &self.dimmer_node, c"win_bg");
                g.image(&self.dimmer_node, &self.dimmer, &art.common().scene, c"win_bg", IN, true);
            }
        }
        g.child(&self.root, &self.node, c"win");
        g.reserve(&self.node, 6);
        g.image(&self.node, &self.image, &art.window().scene, c"win", IN, true);
        g.child(&self.node, &self.title_node, c"text_title");
        g.follow(&self.title_node, &self.title_follow, self.image.animation(), c"p_win_title_c");
        g.text(&self.title_node, &self.title, 0x24, c"", CENTRED);
        g.enter(&self.root, priority);
        (self.stage, self.since) = (Stage::Opening, g.pass());
        self.shape.clear();
        art.count(|n| n.built += 1);
    }
    /// The parts first, then their nodes; what hangs on the window itself leaves it.
    fn release_content(&mut self, g: &Game) {
        self.release_keyboard(g);
        for b in &self.buttons {
            b.release_parts(g);
        }
        g.release(&self.buttons_follow);
        for r in &self.rows {
            g.release(&r.image);
            g.release(&r.detail);
            g.release(&r.detail_place);
            g.release(&r.text);
            g.release(&r.place);
        }
        g.release(&self.frame);
        g.release(&self.frame_place);
        g.release(&self.frame_node);
        g.release(&self.body);
        g.release(&self.body_place);
        g.release(&self.content_follow);
        g.release(&self.hints);
        g.release(&self.hints_place);
        g.release(&self.notice);
        g.release(&self.notice_place);
        for node in [&self.content, &self.buttons_node, &self.hints_node, &self.notice_node] {
            g.detach(node);
        }
        for b in self.buttons.drain(..) {
            b.release_label(g);
            g.release(&b.node);
        }
        for r in self.rows.drain(..) {
            g.release(&r.detail_node);
            g.release(&r.node);
        }
        self.framed = false;
        for node in [&self.body_node, &self.content, &self.buttons_node, &self.hints_node, &self.notice_node] {
            g.release(node);
        }
    }
    pub fn release_keyboard(&mut self, g: &Game) {
        if let Some(keyboard) = self.keyboard.take() {
            keyboard.release(g);
        }
    }
    pub fn release(&mut self, g: &Game, art: &Art) {
        if !self.root.there() {
            return;
        }
        g.leave(&self.root);
        self.release_content(g);
        g.release(&self.title);
        g.release(&self.title_follow);
        g.release(&self.title_node);
        g.release(&self.image);
        g.release(&self.aside);
        g.release(&self.node);
        g.release(&self.dimmer);
        g.release(&self.dimmer_node);
        g.release(&self.back);
        g.release(&self.back_node);
        g.release(&self.place);
        g.release(&self.root);
        self.stage = Stage::Closed;
        self.shape.clear();
        art.count(|n| n.released += 1);
    }
    pub fn close(&mut self, g: &Game) {
        if self.stage.up() {
            g.turn(&self.image, OUT);
            g.turn(&self.dimmer, OUT);
            (self.stage, self.since) = (Stage::Closing, g.pass());
        }
    }
    /// From opening to shown, and from closing to gone.
    pub fn animate(&mut self, g: &Game, art: &Art, what: &str) {
        let pass = g.pass();
        let waited = pass.wrapping_sub(self.since);
        let over = |image: &Image| g.done(image) || waited > PATIENCE;
        match self.stage {
            Stage::Opening if over(&self.image) => {
                g.turn(&self.image, LOOP);
                g.turn(&self.dimmer, LOOP);
                say!(g.host, "portable.pc_ui {what} window shown (_in {waited} passes) pass={pass}");
                (self.stage, self.since) = (Stage::Shown, pass);
            }
            Stage::Closing if over(&self.image) => {
                self.release(g, art);
                say!(g.host, "portable.pc_ui {what} window closed (_out) and released pass={pass}");
            }
            _ => {}
        }
    }
    pub fn fill(&mut self, g: &Game, art: &Art, c: &Content) {
        let shape = c.shape();
        if shape != self.shape {
            if !self.shape.is_empty() {
                art.count(|n| n.rebuilt += 1);
            }
            self.shape = shape;
            self.release_content(g);
            self.build(g, art, c);
        }
        self.update(g, c);
    }
    /// The text area reaches from about -270 to 230 around the window's own middle.
    fn build(&mut self, g: &Game, art: &Art, c: &Content) {
        const LINE: f32 = 36.0;
        const TOP: f32 = -262.0;
        g.say(&self.title, c.title);
        let animation = self.image.animation();
        g.child(&self.node, &self.content, c"pcr_content");
        g.follow(&self.content, &self.content_follow, animation, c"p_win_main_c");
        g.reserve(&self.content, 2 * c.rows.len() as u32 + 2);
        let body = wrap(c.body, if c.rows.is_empty() { 64 } else { 70 });
        let lines = if body.is_empty() { 0 } else { 1 + body.to_bytes().iter().filter(|c| **c == b'\n').count() };
        let body_height = lines as f32 * LINE;
        let height = |r: &Entry| if r.detail.is_empty() { 52.0 } else { 72.0 };
        let rows_height = if c.looks { 330.0 } else { c.rows.iter().fold(0.0, |sum: f32, r| sum + height(r)) };
        let gap = if lines > 0 && !c.rows.is_empty() { 24.0 } else { 0.0 };
        let total = body_height + gap + rows_height;
        let mut y = if c.looks { TOP } else { (-20.0 - total * 0.5).max(TOP) };
        if lines > 0 {
            g.child(&self.content, &self.body_node, c"pcr_body");
            g.place_at(&self.body_node, &self.body_place, 0.0, y + body_height * 0.5);
            g.text(&self.body_node, &self.body, 0x1c, &body, CENTRED);
            y += body_height + gap;
        }
        if c.looks {
            self.rows = LOOKS.into_iter().zip(if self.beside { [-215.0, 215.0] } else { [-300.0, 300.0] }).map(|(name, x)| self.look(g, art, name, x, y + 200.0)).collect();
        } else if !c.rows.is_empty() {
            // Before the rows: under their text.
            g.child(&self.content, &self.frame_node, c"btn_sel");
            g.place(&self.frame_node, &self.frame_place);
            g.image(&self.frame_node, &self.frame, &art.window().scene, c"btn_sel", PLAIN, true);
            g.stretch(&self.frame_place, 2.95, 0.72);
            g.show(&self.frame_node, false);
            for r in &c.rows {
                let row = self.row(g, r, y, height(r));
                y += row.height;
                self.rows.push(row);
            }
        }
        if !c.buttons.is_empty() {
            let count = c.buttons.len();
            g.child(&self.node, &self.buttons_node, c"pcr_buttons");
            g.reserve(&self.buttons_node, count as u32);
            g.follow(&self.buttons_node, &self.buttons_follow, animation, c"p_btn_center_c");
            // Two are at the window's own marks for a left and a right one.
            let step = if count == 2 { 505.0 } else { 330.0 };
            let built = c.buttons.iter().enumerate().map(|(i, b)| Button::new(g, art, &self.buttons_node, b.label, spread(i, count, step), 0.0));
            self.buttons = built.collect();
        }
        if !c.hints.is_empty() {
            hints(g, &self.root, (&self.hints_node, &self.hints_place, &self.hints), c.hints);
        }
        if !c.notice.is_empty() {
            g.child(&self.root, &self.notice_node, c"pcr_notice");
            g.place_at(&self.notice_node, &self.notice_place, 960.0, 132.0);
            g.text(&self.notice_node, &self.notice, 0x1c, c.notice, CENTRED);
            g.paint(&self.notice, GOLD, 1.0);
        }
    }
    fn look(&self, g: &Game, art: &Art, name: &CStr, x: f32, y: f32) -> Row {
        let row = Row { y, height: 330.0, state: OFF, ..Row::default() };
        g.child(&self.content, &row.node, name);
        g.place_at(&row.node, &row.place, x, y);
        if self.beside {
            /* between the list and the edge of the screen there is less room for the two */
            g.stretch(&row.place, 0.72, 0.72);
        }
        g.image(&row.node, &row.image, &art.looks().scene, name, OFF, false);
        row
    }
    fn row(&self, g: &Game, r: &Entry, top: f32, height: f32) -> Row {
        let y = top + height * 0.5;
        let row = Row { y, height, ..Row::default() };
        let two = !r.detail.is_empty();
        g.child(&self.content, &row.node, c"pcr_row");
        g.place_at(&row.node, &row.place, 0.0, if two { y - 12.0 } else { y });
        g.text(&row.node, &row.text, 0x20, r.label, CENTRED);
        if two {
            g.child(&self.content, &row.detail_node, c"pcr_row_detail");
            g.place_at(&row.detail_node, &row.detail_place, 0.0, y + 19.0);
            g.text(&row.detail_node, &row.detail, 0x16, r.detail, CENTRED);
        }
        row
    }
    /// The focus and what can be chosen: colours and states only.
    fn update(&mut self, g: &Game, c: &Content) {
        let mut framed = false;
        for (row, r) in self.rows.iter_mut().zip(&c.rows) {
            if row.image.there() {
                let state = if r.focused || r.selected { ON } else { OFF };
                if row.state != state {
                    g.turn(&row.image, state);
                    row.state = state;
                }
                continue;
            }
            if r.focused && self.frame_node.there() {
                g.move_to(&self.frame_place, 0.0, row.y);
                g.stretch(&self.frame_place, 2.95, if row.height > 60.0 { 0.98 } else { 0.72 });
                framed = true;
            }
            let opacity = if r.enabled { 1.0 } else { 0.6 };
            g.paint(
                &row.text,
                if r.focused {
                    GOLD
                } else if r.enabled {
                    WHITE
                } else {
                    GREY
                },
                opacity,
            );
            g.paint(&row.detail, if r.focused { GOLD_DIM } else { DIM }, opacity);
            if r.selected && !r.focused {
                g.paint(&row.text, GOLD_DIM, 1.0);
            }
        }
        if self.frame_node.there() && framed != self.framed {
            g.show(&self.frame_node, framed);
            self.framed = framed;
        }
        for (button, b) in self.buttons.iter_mut().zip(&c.buttons) {
            button.update(g, b.enabled, b.focused);
        }
    }
    /// Hidden under the settings, but for the background, which goes on hiding what the game shows behind it.
    pub fn show(&self, g: &Game, on: bool) {
        for node in [&self.node, &self.hints_node, &self.notice_node, &self.dimmer_node] {
            if node.there() {
                g.show(node, on);
            }
        }
    }
    /// The button that is there on the screen.
    pub fn button_at(&self, g: &Game, [x, y]: [f32; 2], inside: impl Fn(f32, f32) -> bool) -> Option<usize> {
        self.buttons.iter().position(|b| g.position(b.node.get()).is_some_and(|[cx, cy]| inside(x - cx, y - cy)))
    }
}
/// What the keys do, at the lower edge of the screen.
pub fn hints(g: &Game, root: &Node, (node, place, out): (&Node, &Place, &Text), said: &CStr) {
    g.child(root, node, c"pcr_hints");
    g.place_at(node, place, 960.0, 1046.0);
    g.text(node, out, 0x18, said, CENTRED);
    g.paint(out, INK, 1.0);
}
