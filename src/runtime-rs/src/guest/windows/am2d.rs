//! The game's own 2D code (`am2d`), as its window builders call it. What each function does, and which builder it was learnt
//! from, is told in `src/guest/boot/pcui/guest_windows.inc`.
//!
//! A tree of nodes; each has components (a place, a picture, a text ...). Both are counted by the game: a handle here is one
//! reference, given back with `release`.
use super::{Host, paint::INK};
use crate::guest::eh::machine::{Cpu, Memory};
use std::{cell::Cell, ffi::CStr, ptr::null};

/// The states of a picture with an animation for each; `PLAIN` is the picture itself, without one.
pub const IN: u32 = 0;
pub const NONE: u32 = 1;
pub const LOOP: u32 = 2;
pub const ON: u32 = 3;
pub const OFF: u32 = 4;
pub const OUT: u32 = 6;
pub const PLAIN: u32 = 8;

/// What the game gives and takes through its address.
fn address<T>(cell: &Cell<T>) -> u64 {
    cell.as_ptr().expose_provenance() as u64
}
pub trait Counted {
    /// The game's function that takes a reference back.
    const RELEASE: u64;
    fn cell(&self) -> &Cell<u64>;
    fn get(&self) -> u64 {
        self.cell().get()
    }
    fn there(&self) -> bool {
        self.get() != 0
    }
    fn at(&self) -> u64 {
        address(self.cell())
    }
    /// For a function that fills it.
    fn empty(&self) -> u64 {
        self.cell().set(0);
        self.at()
    }
}
macro_rules! counted {
    ($($(#[$doc:meta])* $name:ident $release:literal)*) => { $(
        $(#[$doc])*
        #[derive(Default)]
        #[repr(transparent)]
        pub struct $name(Cell<u64>);
        impl Counted for $name {
            const RELEASE: u64 = $release;
            fn cell(&self) -> &Cell<u64> {
                &self.0
            }
        }
    )* };
}
counted! {
    Node 0x22_6cc0
    /// Where a node is, against its parent.
    Place 0x22_6e80
    /// The place of a node that follows a mark in a picture.
    Follow 0x22_6a60
    Image 0x22_6a40
    Text 0x22_6e40
    Replacer 0x22_6a20
    Companion 0x22_6dd0
    Animation 0x22_6960
}
impl Image {
    /// Its animation, for functions that want that.
    pub fn animation(&self) -> u64 {
        if self.there() { self.get() + 0x50 } else { 0 }
    }
}

/// A layout of the game with its pictures: their two numbers.
#[derive(Default)]
pub struct Layout {
    ids: Cell<u64>,
    made: Cell<bool>,
}
/// The scene in it.
#[derive(Default)]
pub struct Scene {
    ids: Cell<u64>,
    made: Cell<bool>,
}
/// The part of a window that takes touches.
#[derive(Default)]
#[repr(C, align(16))]
pub struct Touched {
    bytes: Cell<[u64; 4]>,
    made: Cell<bool>,
}

/// A text as the game's functions take it: its begin and its end.
#[repr(C)]
struct Span([*const u8; 2]);
impl Span {
    fn of(text: &CStr) -> Self {
        Self([text.to_bytes().as_ptr_range().start, text.to_bytes().as_ptr_range().end])
    }
    fn at(&self) -> u64 {
        self.0.iter().for_each(|end| {
            end.expose_provenance();
        });
        self.0.as_ptr().expose_provenance() as u64
    }
}

/// The game, in the pass that is on now.
#[derive(Clone, Copy)]
pub struct Game<'a> {
    pub host: &'a Host,
    cpu: *mut Cpu,
    memory: Memory,
}
impl<'a> Game<'a> {
    /// # Safety
    /// The game's main thread with its registers, at a place where it may be called.
    pub unsafe fn new(host: &'a Host, cpu: *mut Cpu) -> Self {
        // SAFETY: the caller's promise; the addresses are those of the game's nodes and components.
        Self { host, cpu, memory: unsafe { Memory::open() } }
    }
    pub fn pass(&self) -> u32 {
        self.host.passes()
    }
    fn call_real(&self, function: u64, args: &[u64], real: *const f32, vector: u32) -> u64 {
        // SAFETY: the host's function, with the arguments that the game's own builders use.
        unsafe { (self.host.call)(self.cpu, function, args.as_ptr(), args.len() as u32, real, vector) }
    }
    fn call(&self, function: u64, args: &[u64]) -> u64 {
        self.call_real(function, args, null(), 0)
    }

    pub fn load(&self, layout: &Layout, name: &CStr) {
        self.call(0x17_9720, &[address(&layout.ids)]);
        layout.made.set(true);
        self.call(0x17_c060, &[address(&layout.ids), Span::of(name).at()]);
    }
    pub fn loaded(&self, layout: &Layout) -> bool {
        layout.made.get() && self.call(0x17_b620, &[address(&layout.ids)]) & 0xff != 0
    }
    pub fn unload(&self, layout: &Layout) {
        if layout.made.replace(false) {
            self.call(0x17_97a0, &[address(&layout.ids)]);
        }
        layout.ids.set(0);
    }
    pub fn scene(&self, layout: &Layout, out: &Scene) {
        self.call(0x17_c170, &[address(&layout.ids) + 4, address(&out.ids), 0]);
        out.made.set(true);
    }
    pub fn free_scene(&self, scene: &Scene) {
        if scene.made.replace(false) {
            self.call(0x17_9760, &[address(&scene.ids)]);
        }
    }

    pub fn release<T: Counted>(&self, thing: &T) {
        if thing.there() {
            self.call(T::RELEASE, &[thing.at()]);
        }
        thing.cell().set(0);
    }
    pub fn root(&self, node: &Node, name: &CStr) {
        self.call(0x22_9a60, &[node.at()]);
        self.name(node, name);
    }
    /// The game puts a child into its parent's list without a look at the list's end: room is made first, as its builders do.
    pub fn child(&self, parent: &Node, child: &Node, name: &CStr) {
        child.empty();
        if parent.there() {
            let at = parent.get();
            let [count, room]: [u16; 2] = [0x18, 0x1a].map(|field| self.memory.get(at + field));
            if count >= room || self.memory.get::<u64>(at + 0x10) == 0 {
                self.reserve(parent, u32::from(count) + 1);
            }
            self.call(0x22_8160, &[parent.at(), child.at()]);
        }
        self.name(child, name);
    }
    fn name(&self, node: &Node, name: &CStr) {
        self.call(0x22_fa90, &[node.at(), Span::of(name).at()]);
    }
    pub fn reserve(&self, node: &Node, children: u32) {
        self.call(0x22_f620, &[node.at(), children.into()]);
    }
    pub fn show(&self, node: &Node, on: bool) {
        self.call(0x22_f6f0, &[node.at(), on.into()]);
    }
    /// Out of its parent, whose reference is given back.
    pub fn detach(&self, node: &Node) {
        if node.there() && self.memory.get::<u64>(node.get() + 8) != 0 {
            let parents = Node::default();
            self.call(0x23_0660, &[node.at(), parents.at()]);
            self.release(&parents);
        }
    }
    /// Onto the screen, above what has a lower priority.
    pub fn enter(&self, root: &Node, priority: u32) {
        let layer = self.call(0x22_b320, &[2, priority.into()]) as u32;
        self.call(0x22_88e0, &[root.at(), layer.into()]);
    }
    pub fn leave(&self, root: &Node) {
        if root.there() {
            self.call(0x22_f020, &[root.at()]);
        }
    }
    /// Where a node is on the screen.
    pub fn position(&self, node: u64) -> Option<[f32; 2]> {
        let matrix = if node != 0 { self.call(0x23_14b0, &[node]) } else { 0 };
        (matrix != 0).then(|| [12, 28].map(|field| f32::from_bits(self.memory.get(matrix + field))))
    }

    pub fn place(&self, node: &Node, out: &Place) {
        self.call(0x3c_def0, &[node.at(), out.empty()]);
    }
    pub fn place_at(&self, node: &Node, out: &Place, x: f32, y: f32) {
        self.place(node, out);
        self.move_to(out, x, y);
    }
    fn write(&self, thing: &impl Counted, fields: &[(u64, u32)]) {
        if thing.there() {
            for &(field, value) in fields {
                self.memory.set(thing.get() + field, value);
            }
        }
    }
    pub fn move_to(&self, place: &Place, x: f32, y: f32) {
        self.write(place, &[(0x34, x.to_bits()), (0x44, y.to_bits())]);
    }
    pub fn stretch(&self, place: &Place, x: f32, y: f32) {
        self.write(place, &[(0x28, x.to_bits()), (0x3c, y.to_bits())]);
    }
    /// The node follows this mark of a picture.
    pub fn follow(&self, node: &Node, out: &Follow, animation: u64, mark: &CStr) {
        self.call(0x22_27e0, &[node.at(), out.empty()]);
        self.call(0x22_c9f0, &[out.at(), animation, Span::of(mark).at(), 1]);
    }

    pub fn image(&self, node: &Node, out: &Image, scene: &Scene, name: &CStr, state: u32, repeat: bool) {
        #[repr(align(16))]
        struct Spec(Cell<[u8; 16]>);
        let spec = Spec(Cell::new([0; 16]));
        self.call(0x22_2670, &[node.at(), out.empty()]);
        self.call(0x22_c870, &[out.at(), address(&scene.ids), Span::of(name).at(), address(&spec.0), state.into(), repeat.into()]);
    }
    pub fn turn(&self, image: &Image, state: u32) {
        if image.there() {
            self.call(0x23_0230, &[image.at(), state.into()]);
        }
    }
    /// The animation of its state has ended.
    pub fn done(&self, image: &Image) -> bool {
        image.there() && self.call(0x22_d930, &[image.animation()]) & 1 != 0
    }
    /// The picture under a window, which its builders put there by the name of the file.
    pub fn base(&self, node: &Node, image: &Image, picture: &CStr, slices: bool, last: bool) {
        if node.there() && image.there() {
            let (replacer, companion, animation) = (Replacer::default(), Companion::default(), Animation::default());
            self.call(0x3c_dc10, &[node.at(), replacer.at()]);
            self.call(0x22_31e0, &[node.at(), companion.at()]);
            self.call(0x22_5b70, &[animation.at(), image.animation()]);
            let picture = Span::of(picture);
            self.call(0x22_c640, &[replacer.at(), companion.at(), animation.at(), picture.at(), slices.into(), last.into()]);
            self.release(&animation);
            self.release(&companion);
            self.release(&replacer);
        }
    }
    /// Touches do not go through it.
    pub fn block(&self, image: &Image) {
        if image.there() && self.memory.get::<u64>(image.get() + 0x58) != 0 {
            self.call(0x22_f780, &[image.at(), 1]);
        }
    }
    pub fn touched(&self, out: &Touched, scene: &Scene) {
        self.call(0x22_5c20, &[address(&out.bytes)]);
        self.call_real(0x22_bff0, &[address(&out.bytes), address(&scene.ids), Span::of(c"").at(), 0, 1, 1], &0.0, 3);
        out.made.set(true);
    }
    pub fn free_touched(&self, touched: &Touched) {
        if touched.made.replace(false) {
            self.call(0x22_69d0, &[address(&touched.bytes)]);
        }
    }
    /// A button of the window itself, at its mark there.
    pub fn button(&self, out: &Image, window: &Image, scene: &Scene, name: &CStr, mark: &CStr, touched: &Touched) {
        let touched = if touched.made.get() { address(&touched.bytes) } else { 0 };
        let (name, mark) = (Span::of(name), Span::of(mark));
        let args = [out.empty(), window.animation(), address(&scene.ids), name.at(), mark.at(), touched, OFF.into()];
        self.call(0x22_82d0, &args);
    }
    /// The node that a picture belongs to.
    pub fn node_of(&self, image: &Image) -> u64 {
        if image.there() { self.memory.get(image.get() + 0x18) } else { 0 }
    }

    /// In the game's font. `layout`: `CENTRED` or `FROM_LEFT`, as the game's numbers.
    pub fn text(&self, node: &Node, out: &Text, size: u32, text: &CStr, layout: u32) {
        self.call(0x3c_dd80, &[node.at(), out.empty()]);
        self.call(0x22_f7c0, &[out.at(), 0, size.into(), size.into(), 2]);
        self.call(0x22_fb80, &[out.at(), layout.into()]);
        self.call(0x22_fb50, &[out.at(), 0]);
        self.call(0x22_fd90, &[out.at(), Span::of(text).at()]);
    }
    pub fn say(&self, text: &Text, new: &CStr) {
        if text.there() {
            self.call(0x22_fd90, &[text.at(), Span::of(new).at()]);
        }
    }
    /// The game's light outline is for dark text on a picture; around light text it runs into the letters.
    pub fn paint(&self, text: &Text, colour: u32, opacity: f32) {
        if text.there() {
            self.call(0x22_fb50, &[text.at(), (colour == INK).into()]);
        }
        self.write(text, &[(0x4c, colour), (0x54, opacity.to_bits())]);
    }
    /// A sound of the game, by its name.
    pub fn sound(&self, name: &CStr) {
        self.call_real(0xd3_27e0, &[name.as_ptr().expose_provenance() as u64, 0, 0], &1.0, 1);
    }
}
/// Layouts of a text around its node.
pub const CENTRED: u32 = 0x1_0024;
pub const FROM_LEFT: u32 = 0x1_0020;
