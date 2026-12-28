//! The settings menu over the game, as the game's own option window: its dimmer, its window with the close button, and a page
//! that follows the window's own mark. Pages are tabs; a row is a label and a value with the game's - and + buttons.
use super::{
    Art,
    am2d::{CENTRED, Counted, FROM_LEFT, Follow, Game, IN, Image, LOOP, NONE, Node, OFF, ON, OUT, PLAIN, Place, Text, Touched},
    paint::{DIM, GOLD, Line, RED, WHITE},
    window::{Button, PATIENCE, Stage, Window, hints, spread, text},
};
use crate::overlay::ffi::{Row as Given, View};
use std::ffi::{CStr, CString, c_int};

/// Around the page's mark.
const MOST: usize = 12;
const TAB_Y: f32 = -318.0;
const TAB_STEP: f32 = 196.0;
const ROW_Y: f32 = -256.0;
const ROW_STEP: f32 = 44.0;
const LABEL_X: f32 = -446.0;
const VALUE_X: f32 = 258.0;
const LESS_X: f32 = 64.0;
const MORE_X: f32 = 452.0;
const HELP_Y: f32 = 286.0;
const BUTTON_Y: f32 = 352.0;
const BUTTON_STEP: f32 = 330.0;
/// Above everything of the PC's menu.
pub const PRIORITY: u32 = 0x2f;

/* `FGO_MENU_ROW_*` */
const INFO: u8 = 0;
const CHOICE: u8 = 1;
const RANGE: u8 = 2;
const ACTION: u8 = 3;
/* `FGO_MENU_ACT_*` */
const TO_TAB: c_int = 0;
const TO_ROW: c_int = 1;
const TO_BUTTON: c_int = 2;
const CLOSE: c_int = 3;
pub const YES: c_int = 4;
pub const NO: c_int = 5;

/// What the overlay is told about a press: `fgo_overlay_menu_action`, and what the log calls it.
pub struct Act {
    pub action: c_int,
    pub index: usize,
    pub by: c_int,
    pub what: &'static str,
}

/// Sizes that a test may change.
pub struct Look {
    pub button: f32,
    pub frame: [f32; 2],
    pub label: u32,
}
impl Look {
    pub fn new() -> Self {
        let number = |name, other| super::environment(name).and_then(|v| v.trim().parse().ok()).unwrap_or(other);
        let flags = super::environment("FGO_PC_UI_SET_LFLAGS").map_or(FROM_LEFT, |v| super::whole(&v));
        Self { button: number("FGO_PC_UI_SET_PM", 0.5), frame: [number("FGO_PC_UI_SET_FRAME", 3.15), number("FGO_PC_UI_SET_FRAME_Y", 0.62)], label: flags }
    }
}

/// One of the - and + buttons.
#[derive(Default)]
struct Step {
    node: Node,
    place: Place,
    image: Image,
    state: u32,
}
impl Step {
    fn new(g: &Game, art: &Art, page: &Node, name: &CStr, [x, y]: [f32; 2], scale: f32) -> Self {
        let step = Self { state: OFF, ..Self::default() };
        g.child(page, &step.node, name);
        g.place_at(&step.node, &step.place, x, y);
        g.stretch(&step.place, scale, scale);
        g.image(&step.node, &step.image, &art.window().scene, name, OFF, false);
        step
    }
    fn turn(&mut self, g: &Game, state: u32) {
        if self.state != state {
            g.turn(&self.image, state);
            self.state = state;
        }
    }
    fn release(&self, g: &Game) {
        g.release(&self.image);
        g.release(&self.place);
        g.detach(&self.node);
        g.release(&self.node);
    }
}
struct Row {
    label: Line,
    value: Line,
    steps: Option<[Step; 2]>,
    /// In the view.
    index: usize,
}
/// What is rebuilt when the page changes its rows.
struct Page {
    tabs: Vec<Line>,
    focus_node: Node,
    focus_place: Place,
    focus: Image,
    rows: Vec<Row>,
    help: Line,
    buttons: Vec<Button>,
    hints_node: Node,
    hints_place: Place,
    hints: Text,
    hinted: CString,
}

#[derive(Default)]
pub struct Settings {
    pub stage: Stage,
    since: u32,
    root: Node,
    place: Place,
    dimmer_node: Node,
    dimmer: Image,
    node: Node,
    image: Image,
    close: Image,
    touched: Touched,
    content: Node,
    follow: Follow,
    page: Option<Page>,
    shape: Vec<u8>,
    /// The first row that is shown.
    first: usize,
    pub built: u32,
    pub released: u32,
}
/// At most `room` characters, the last three being dots then.
fn cut(value: &CStr, room: usize) -> CString {
    let bytes = value.to_bytes();
    let shown = if bytes.len() > room { [&bytes[..room - 3], b"..."].concat() } else { bytes.to_vec() };
    CString::new(shown).unwrap_or_default()
}
fn rows_of(v: &View) -> &[Given] {
    &v.row[..v.rows as usize]
}
impl Settings {
    /// As the game's own builder does, in its order.
    pub fn open(&mut self, g: &Game, art: &Art) {
        g.root(&self.root, c"pcr_settings");
        g.reserve(&self.root, 4);
        g.place(&self.root, &self.place);
        g.child(&self.root, &self.dimmer_node, c"win_bg");
        g.image(&self.dimmer_node, &self.dimmer, &art.common().scene, c"win_bg", LOOP, true);
        g.base(&self.dimmer_node, &self.dimmer, c"SEL_CMN_win_bg.pic", false, false);
        g.block(&self.dimmer);
        let scene = &art.option().scene;
        g.child(&self.root, &self.node, c"win_game_option");
        g.reserve(&self.node, 8);
        g.image(&self.node, &self.image, scene, c"win_game_option", IN, true);
        g.base(&self.node, &self.image, c"GAM_OPTION_win_base_01", true, true);
        g.touched(&self.touched, scene);
        g.button(&self.close, &self.image, scene, c"btn_close", c"p_btn_close_c", &self.touched);
        (self.page, self.first) = (None, 0);
        self.shape.clear();
        g.enter(&self.root, PRIORITY);
        (self.stage, self.since) = (Stage::Opening, g.pass());
        self.built += 1;
        art.count(|n| n.built += 1);
        say!(g.host, "portable.pc_ui settings: the game option window (GAM_OPTION win_game_option) built pass={}", self.since);
    }
    fn release_page(&mut self, g: &Game) {
        let Some(page) = self.page.take() else { return };
        for line in page.tabs.iter().chain([&page.help]) {
            line.release(g);
        }
        for row in &page.rows {
            row.label.release(g);
            row.value.release(g);
            row.steps.iter().flatten().for_each(|step| step.release(g));
        }
        for b in &page.buttons {
            b.release_parts(g);
            b.release_label(g);
            g.detach(&b.node);
            g.release(&b.node);
        }
        g.release(&page.focus);
        g.release(&page.focus_place);
        g.detach(&page.focus_node);
        g.release(&page.focus_node);
        g.release(&page.hints);
        g.release(&page.hints_place);
        g.detach(&page.hints_node);
        g.release(&page.hints_node);
    }
    fn release_content(&mut self, g: &Game) {
        self.release_page(g);
        g.release(&self.follow);
        g.detach(&self.content);
        g.release(&self.content);
    }
    pub fn release(&mut self, g: &Game, art: &Art) {
        if !self.root.there() {
            return;
        }
        g.leave(&self.root);
        self.release_content(g);
        g.release(&self.close);
        g.free_touched(&self.touched);
        g.release(&self.image);
        g.release(&self.node);
        g.release(&self.dimmer);
        g.release(&self.dimmer_node);
        g.release(&self.place);
        g.release(&self.root);
        self.stage = Stage::Closed;
        self.shape.clear();
        self.released += 1;
        art.count(|n| n.released += 1);
        say!(g.host, "portable.pc_ui settings window released pass={}", g.pass());
    }
    pub fn close(&mut self, g: &Game) {
        if self.stage.up() {
            g.turn(&self.image, OUT);
            g.turn(&self.dimmer, OUT);
            (self.stage, self.since) = (Stage::Closing, g.pass());
        }
    }
    pub fn animate(&mut self, g: &Game, art: &Art) {
        let pass = g.pass();
        let waited = pass.wrapping_sub(self.since);
        let over = |image: &Image| g.done(image) || waited > PATIENCE;
        match self.stage {
            Stage::Opening if over(&self.image) => {
                g.turn(&self.image, LOOP);
                say!(g.host, "portable.pc_ui settings window shown (_in {waited} passes) pass={pass}");
                (self.stage, self.since) = (Stage::Shown, pass);
            }
            Stage::Closing if over(&self.image) => self.release(g, art),
            _ => {}
        }
    }
    /// The page is rebuilt when it has other rows; everything else changes in place.
    pub fn fill(&mut self, g: &Game, art: &Art, look: &Look, v: &View) {
        let rows = rows_of(v);
        let mut first = self.first;
        if let Some(focus) = usize::try_from(v.focus).ok().filter(|f| *f < rows.len()) {
            first = first.min(focus).max((focus + 1).saturating_sub(MOST));
        }
        first = first.min(rows.len().saturating_sub(MOST));
        let mut shape = vec![v.tab as u8, first as u8];
        for r in rows {
            shape.extend(text(&r.label).to_bytes_with_nul());
            shape.push(r.kind);
        }
        if shape != self.shape || self.page.is_none() {
            self.release_content(g);
            g.child(&self.node, &self.content, c"pcr_settings_page");
            g.follow(&self.content, &self.follow, self.image.animation(), c"p_info_contents_c");
            if !self.shape.is_empty() {
                art.count(|n| n.rebuilt += 1);
            }
            (self.shape, self.first) = (shape, first);
            self.page = Some(self.build(g, art, look, v));
        }
        if let Some(page) = &mut self.page {
            page.update(g, v);
        }
    }
    fn build(&self, g: &Game, art: &Art, look: &Look, v: &View) -> Page {
        let (page, key) = (&self.content, &art.window().scene);
        let line = |at, size, said: &CStr, layout| Line::laid_out(g, page, c"pcr_set_text", at, size, said, layout);
        g.reserve(page, (v.tab_name.len() + 4 + MOST * 4 + v.button.len()) as u32);
        let count = v.tabs as usize;
        let tabs = v.tab_name[..count].iter().enumerate();
        let tabs = tabs.map(|(i, name)| line([spread(i, count, TAB_STEP), TAB_Y], 0x1e, text(name), CENTRED)).collect();
        // Before the rows: under their text.
        let (focus_node, focus_place, focus) = (Node::default(), Place::default(), Image::default());
        g.child(page, &focus_node, c"btn_sel");
        g.place(&focus_node, &focus_place);
        g.image(&focus_node, &focus, key, c"btn_sel", PLAIN, true);
        g.stretch(&focus_place, look.frame[0], look.frame[1]);
        let rows = rows_of(v).iter().enumerate().skip(self.first).take(MOST).zip(0..);
        let rows = rows.map(|((index, r), place)| {
            let y = ROW_Y + ROW_STEP * place as f32;
            let label = line([LABEL_X, y], 0x1c, text(&r.label), look.label);
            let value = line([VALUE_X, y], 0x1c, c"", CENTRED);
            let steps = [(c"btn_minus", LESS_X), (c"btn_plus", MORE_X)];
            let steps = matches!(r.kind, CHOICE | RANGE).then(|| steps.map(|(name, x)| Step::new(g, art, page, name, [x, y], look.button)));
            Row { label, value, steps, index }
        });
        let rows = rows.collect();
        let help = line([0.0, HELP_Y], 0x18, c"", CENTRED);
        let count = v.buttons as usize;
        let buttons = v.button[..count].iter().enumerate();
        let buttons = buttons.map(|(i, label)| Button::new(g, art, page, text(label), spread(i, count, BUTTON_STEP), BUTTON_Y)).collect();
        let (hints_node, hints_place, said) = (Node::default(), Place::default(), Text::default());
        hints(g, &self.root, (&hints_node, &hints_place, &said), c"");
        Page { tabs, focus_node, focus_place, focus, rows, help, buttons, hints_node, hints_place, hints: said, hinted: CString::default() }
    }
    /// What a press at this place of the screen is for.
    pub fn hit(&self, g: &Game, look: &Look, v: &View, [x, y]: [f32; 2]) -> Option<Act> {
        if self.stage != Stage::Shown {
            return None;
        }
        let near = |a: f32, b: f32, room: f32| (a - b).abs() < room;
        if g.position(g.node_of(&self.close)).is_some_and(|[cx, cy]| near(x, cx, 44.0) && near(y, cy, 44.0)) {
            return Some(Act { action: CLOSE, index: 0, by: 0, what: "close" });
        }
        let [cx, cy] = g.position(self.content.get())?;
        let (x, y, page) = (x - cx, y - cy, self.page.as_ref()?);
        let count = v.tabs as usize;
        let tab = (0..count).find(|i| near(x, spread(*i, count, TAB_STEP), TAB_STEP * 0.5) && near(y, TAB_Y, 24.0));
        if let Some(index) = tab {
            return Some(Act { action: TO_TAB, index, by: 0, what: "tab" });
        }
        let count = page.buttons.len();
        let button = (0..count).find(|i| near(x, spread(*i, count, BUTTON_STEP), 150.0) && near(y, BUTTON_Y, 36.0));
        if let Some(index) = button {
            return Some(Act { action: TO_BUTTON, index, by: 0, what: "button" });
        }
        let row = page.rows.iter().zip(0..).find(|(_, i)| near(y, ROW_Y + ROW_STEP * *i as f32, ROW_STEP * 0.5))?.0;
        let (given, half) = (&v.row[row.index], look.button * 54.0);
        let by = match &row.steps {
            Some(_) if near(x, LESS_X, half) => -1,
            Some(_) if near(x, MORE_X, half) => 1,
            _ if x.abs() < 520.0 => (given.focused != 0 && given.kind != INFO).into(),
            _ => return None,
        };
        Some(Act { action: TO_ROW, index: row.index, by, what: "row" })
    }
}
impl Page {
    fn update(&mut self, g: &Game, v: &View) {
        let asked = v.confirm != 0;
        for (i, (tab, name)) in self.tabs.iter_mut().zip(&v.tab_name).enumerate() {
            let on = i as c_int == v.tab;
            tab.say(g, text(name));
            tab.paint(g, if on { GOLD } else { DIM }, if on { 1.0 } else { 0.75 });
        }
        let mut framed = false;
        for (i, row) in self.rows.iter_mut().enumerate() {
            let r = &v.row[row.index];
            let (on, info) = (r.focused != 0 && !asked, r.kind == INFO);
            let value = if r.kind == ACTION { CString::default() } else { cut(text(&r.value), if info { 34 } else { 44 }) };
            let opacity = if info { 0.85 } else { 1.0 };
            let colour = |other| {
                if on {
                    GOLD
                } else if info {
                    DIM
                } else {
                    other
                }
            };
            row.label.say(g, text(&r.label));
            row.label.paint(g, colour(if r.restart_changed != 0 { RED } else { WHITE }), opacity);
            row.value.say(g, &value);
            row.value.paint(g, colour(WHITE), opacity);
            for (step, end) in row.steps.iter_mut().flatten().zip([r.first, r.last]) {
                step.turn(
                    g,
                    if r.kind == RANGE && end != 0 {
                        NONE
                    } else if on {
                        ON
                    } else {
                        OFF
                    },
                );
            }
            if on {
                g.move_to(&self.focus_place, 0.0, ROW_Y + ROW_STEP * i as f32);
                framed = true;
            }
        }
        g.show(&self.focus_node, framed);
        for (i, button) in self.buttons.iter_mut().enumerate() {
            button.update(g, true, v.focus == v.rows && v.button_focus == i as c_int && !asked);
        }
        // The question's own help and keys are shown while it is asked.
        let status = text(&v.status);
        self.help.say(
            g,
            if asked {
                c""
            } else if status.is_empty() {
                text(&v.help)
            } else {
                status
            },
        );
        self.help.paint(g, if status.is_empty() { DIM } else { GOLD }, 1.0);
        if self.hints_node.there() {
            g.show(&self.hints_node, !asked);
        }
        if self.hinted.as_c_str() != text(&v.hints) && self.hints.there() {
            self.hinted = text(&v.hints).into();
            g.say(&self.hints, &self.hinted);
        }
    }
}
/// The press on the question whether to quit: its first button is Yes.
pub fn answer(g: &Game, question: &Window, [x, y]: [f32; 2]) -> Option<Act> {
    if question.stage != Stage::Shown {
        return None;
    }
    let index = question.button_at(g, [x, y], |dx, dy| dx.abs() < 150.0 && dy.abs() < 36.0)?;
    Some(Act { action: if index == 0 { YES } else { NO }, index, by: 0, what: "confirmation" })
}
