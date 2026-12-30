//! A line of text at a place, and the colours. Their bytes in memory are red, green, blue, and how solid.
use super::am2d::{CENTRED, Counted, Game, Node, Place, Text};
use std::ffi::{CStr, CString};

pub const RED: u32 = 0xff82_96ff;
pub const INK: u32 = 0xff6a_3a20;
pub const WHITE: u32 = 0xffff_ffff;
pub const GOLD: u32 = 0xff50_c8f0;
pub const GOLD_DIM: u32 = 0xff8a_d8f0;
pub const DIM: u32 = 0xffd0_d0d0;
pub const OFF: u32 = 0xff60_6060;

#[derive(Default)]
pub struct Line {
    node: Node,
    place: Place,
    text: Text,
    /// What the game was told last. 0: no colour yet.
    colour: u32,
    said: CString,
}
impl Line {
    pub fn new(g: &Game, parent: &Node, name: &CStr, at: [f32; 2], size: u32, said: &CStr) -> Self {
        Self::laid_out(g, parent, name, at, size, said, CENTRED)
    }
    pub fn laid_out(g: &Game, parent: &Node, name: &CStr, [x, y]: [f32; 2], size: u32, said: &CStr, layout: u32) -> Self {
        let line = Self { said: said.into(), ..Self::default() };
        g.child(parent, &line.node, name);
        g.place_at(&line.node, &line.place, x, y);
        g.text(&line.node, &line.text, size, said, layout);
        line
    }
    pub fn say(&mut self, g: &Game, new: &CStr) {
        if self.said.as_c_str() != new {
            g.say(&self.text, new);
            self.said = new.into();
        }
    }
    /// The opacity goes with the colour: it is looked at only when that changes.
    pub fn paint(&mut self, g: &Game, colour: u32, opacity: f32) {
        if self.text.there() && self.colour != colour {
            g.paint(&self.text, colour, opacity);
            self.colour = colour;
        }
    }
    pub fn show(&self, g: &Game, on: bool) {
        g.show(&self.node, on);
    }
    /// Out of a tree that stays.
    pub fn remove(&self, g: &Game) {
        g.release(&self.text);
        g.release(&self.place);
        g.detach(&self.node);
        g.release(&self.node);
    }
    pub fn release(&self, g: &Game) {
        g.release(&self.text);
        g.release(&self.place);
        g.release(&self.node);
    }
}
