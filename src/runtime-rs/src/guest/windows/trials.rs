//! For tests: one window of the game over the PC's menu, or a grid of the game's pictures with their names.
use super::{
    Art, Set,
    am2d::{CENTRED, Game, Image, Node, PLAIN, Place, Text},
    window::{Content, Press, Stage, Window},
};
use std::ffi::{CStr, CString};

const GRID: &str = "KEY_WIN:btn_ok:4;KEY_WIN:btn_play:4;KEY_WIN:btn_continue:4;KEY_WIN:btn_delete:4;KEY_WIN:btn_cancel_yes:4;KEY_WIN:btn_go:4;\
                    KEY_WIN:btn_next:4;SEL_MAIN_MENU:btn_back:4;SEL_MAIN_MENU:btn_end:4;SEL_GENDER:btn_male:4;GAM_OPTION:btn_option:3";
const MOST_SETS: usize = 4;
const MOST_CELLS: usize = 24;
/// Passes after which a layout is not waited for any more.
const PATIENCE: u32 = 1800;

pub fn window(g: &Game, art: &Art, dialog: &mut Window) {
    let press = |label, kind, focused| Press { label, kind, enabled: true, focused };
    dialog.open(g, art, c"pcr_poc", 0x20, None);
    dialog.fill(
        g,
        art,
        &Content {
            title: c"PC Rebirth",
            body: c"Fate/Grand Order Arcade on PC. This window is an original am2d window drawn by the game itself.",
            rows: Vec::new(),
            buttons: vec![press(c"OK", 0, true), press(c"Cancel", 1, false)],
            hints: c"",
            notice: c"",
            looks: false,
        },
    );
}

struct Cell {
    set: usize,
    name: CString,
    state: u32,
    /// Its place and its size, when it is not one of the grid.
    put: Option<[f32; 4]>,
    node: Node,
    place: Place,
    image: Image,
    label_node: Node,
    label_place: Place,
    label: Text,
}
#[derive(Default)]
pub struct Gallery {
    stage: Stage,
    since: u32,
    sets: Vec<Set>,
    cells: Vec<Cell>,
    root: Node,
    place: Place,
}
impl Gallery {
    /// `SET:layer:state;...`; what is not that is left out.
    fn ask(&mut self, text: &str) {
        for step in text.split(';') {
            let mut parts = step.split(':');
            let (Some(set), Some(name)) = (parts.next(), parts.next()) else { continue };
            if !(1..32).contains(&set.len()) || !(1..64).contains(&name.len()) || self.cells.len() == MOST_CELLS {
                continue;
            }
            let state = parts.next().and_then(|n| n.parse().ok()).unwrap_or(PLAIN);
            /* `:x:y:width:height`, the last two against its own size */
            let numbers: Vec<f32> = parts.map_while(|n| n.parse().ok()).collect();
            let put = <[f32; 4]>::try_from(numbers).ok();
            let (set, name) = (CString::new(set).unwrap_or_default(), CString::new(name).unwrap_or_default());
            let known = self.sets.iter().position(|s| s.name.as_c_str() == set.as_c_str());
            if known.is_none() && self.sets.len() == MOST_SETS {
                continue;
            }
            let set = known.unwrap_or_else(|| {
                self.sets.push(Set::new(&set));
                self.sets.len() - 1
            });
            let (node, place, image) = <_>::default();
            let (label_node, label_place, label) = <_>::default();
            self.cells.push(Cell { set, name, state, put, node, place, image, label_node, label_place, label });
        }
    }
    /// `menu`: the PC's menu is there to be covered.
    pub fn pass(&mut self, g: &Game, menu: bool) {
        let pass = g.pass();
        match self.stage {
            Stage::Closed if menu => {
                self.ask(&super::environment("FGO_PC_UI_GALLERY").unwrap_or(GRID.into()));
                self.sets.iter().for_each(|s| g.load(&s.layout, &s.name));
                (self.stage, self.since) = (Stage::Opening, pass);
                say!(g.host, "portable.pc_ui gallery: {} cells from {} layouts requested pass={pass}", self.cells.len(), self.sets.len());
            }
            Stage::Opening => {
                if let Some(missing) = self.sets.iter().find(|s| !g.loaded(&s.layout)) {
                    if pass.wrapping_sub(self.since) > PATIENCE {
                        say!(g.host, "portable.pc_ui gallery: layout {} not ready", missing.name.to_string_lossy());
                        self.stage = Stage::Closing;
                    }
                    return;
                }
                self.build(g);
                self.stage = Stage::Shown;
                say!(g.host, "portable.pc_ui gallery built pass={pass}");
            }
            _ => {}
        }
    }
    fn build(&self, g: &Game) {
        self.sets.iter().for_each(|s| g.scene(&s.layout, &s.scene));
        g.root(&self.root, c"pcr_gallery");
        g.reserve(&self.root, self.cells.len() as u32);
        g.place(&self.root, &self.place);
        for (i, c) in self.cells.iter().enumerate() {
            let set = &self.sets[c.set];
            g.child(&self.root, &c.node, &c.name);
            g.place_at(&c.node, &c.place, 240.0 + (i % 4) as f32 * 480.0, 140.0 + (i / 4) as f32 * 240.0);
            g.image(&c.node, &c.image, &set.scene, &c.name, c.state, true);
            if let Some([x, y, wide, high]) = c.put {
                g.move_to(&c.place, x, y);
                g.stretch(&c.place, wide, high);
                continue;
            }
            g.child(&c.node, &c.label_node, c"label");
            g.place_at(&c.label_node, &c.label_place, 0.0, 70.0);
            let label = format!("{} {}/{}", set.name.to_string_lossy(), c.name.to_string_lossy(), c.state);
            g.text(&c.label_node, &c.label, 0x16, &CString::new(label).unwrap_or_default(), CENTRED);
        }
        g.enter(&self.root, 0x20);
    }
    pub fn shutdown(&mut self, g: &Game) {
        if self.stage != Stage::Shown {
            return;
        }
        g.leave(&self.root);
        for c in &self.cells {
            g.release(&c.label);
            g.release(&c.label_place);
            g.release(&c.label_node);
            g.release(&c.image);
            g.release(&c.place);
            g.release(&c.node);
        }
        g.release(&self.place);
        g.release(&self.root);
        for s in &self.sets {
            g.free_scene(&s.scene);
            g.unload(&s.layout);
        }
        self.stage = Stage::Closing;
        say!(g.host, "portable.pc_ui gallery released at shutdown");
    }
}
/// The name of a set of pictures lives as long as it.
impl Set {
    fn new(name: &CStr) -> Self {
        Self { name: name.into(), ..Self::default() }
    }
}
