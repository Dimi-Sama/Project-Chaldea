//! The game's own menus with a gamepad: a frame goes from button to button, and the finger does what the player asks there.
//! What can be touched comes from the game (`guest::places`); what this decides is a finger's touches, nothing else.
//! Everything is in the game's screen of 1920x1080.
use crate::{
    game_input::Direction,
    guest::places::{Kind, Place, SCREEN},
};

type Corners = [f32; 4];
fn middle([x0, y0, x1, y1]: Corners) -> [f32; 2] {
    [(x0 + x1) / 2.0, (y0 + y1) / 2.0]
}
fn size([x0, y0, x1, y1]: Corners) -> [f32; 2] {
    [x1 - x0, y1 - y0]
}
fn holds([x0, y0, x1, y1]: Corners, [x, y]: [f32; 2]) -> bool {
    (x0..x1).contains(&x) && (y0..y1).contains(&y)
}
/// `b` lies in `a`, which is much larger.
fn frames(a: Corners, b: Corners) -> bool {
    let area = |c| size(c)[0] * size(c)[1];
    a[0] <= b[0] + 2.0 && a[1] <= b[1] + 2.0 && a[2] >= b[2] - 2.0 && a[3] >= b[3] - 2.0 && area(a) > 2.0 * area(b)
}

#[derive(Clone, Debug, PartialEq)]
pub struct Spot {
    key: (u64, u32, u32),
    pub corners: Corners,
    /// It is carried to a slot instead of pressed, where there are slots.
    card: bool,
    /// The game's own mark of where to go next.
    next: bool,
    /// The deck's button: nothing can be done with cards before it was pressed once.
    deck: bool,
}

/// What is on the screen now, for the gamepad.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Scene {
    pub spots: Vec<Spot>,
    slots: Vec<Spot>,
    /// Where a finger moves the list.
    list: Option<Corners>,
    /// What leads back.
    back: Option<Corners>,
    /// A window is over the menu.
    window: bool,
    /// It is the window that asks whether to end the game (or one that is made like it): it begins at "No".
    asks: bool,
    /// The quests of a place are open over the map.
    quests: bool,
    /// There is a place for cards, and none in it.
    no_cards: bool,
    /// The whole screen waits for a touch.
    anywhere: bool,
}
/// Of the list of quests that belongs to a place of a map.
const QUESTS: &str = "CtrlUtilDrag";
/// The size of a place of a map.
const PLACE: [f32; 2] = [300.0, 170.0];
/// Where a map has no place: a touch there closes the list of quests.
const NOWHERE: Corners = [600.0, 120.0, 720.0, 180.0];
const CARD_STEP: f32 = 174.0;
const FULL: Corners = [0.0, 0.0, SCREEN[0], SCREEN[1]];
/// "End Game" and the volume, which are there all the time.
fn corner(c: Corners) -> bool {
    (c[0] <= 0.0 && c[3] < 80.0) || (c[0] > 1800.0 && c[1] > 1000.0)
}
/// A card strip is this wide, at least.
fn strip(c: Corners) -> bool {
    let [w, h] = size(c);
    w >= 1000.0 && (150.0..350.0).contains(&h) && c[1] > 700.0
}
impl Scene {
    /// The Terminal's "Grand Order" takes a touch, but is in none of the game's lists. It is above the first of the two flat
    /// buttons ("Chaldea Gate"), and moves with them.
    fn unlisted(&mut self) {
        const ABOVE: [f32; 2] = [203.0, 23.0];
        let Some(list) = self.list.filter(|_| !self.window) else { return };
        let flat = |c: Corners| (c[0] - 1189.0).abs() < 4.0 && (size(c)[0] - 548.0).abs() < 4.0 && size(c)[1] <= 132.0;
        let first = self.spots.iter().filter(|s| flat(s.corners)).min_by(|a, b| a.corners[1].total_cmp(&b.corners[1]));
        let Some(first) = first else { return };
        let c = first.corners;
        /* the list of singularities has the same buttons, further apart */
        if !self.spots.iter().any(|s| flat(s.corners) && (s.corners[1] - c[1] - 149.0).abs() < 4.0) {
            return;
        }
        let corners = [c[0], c[1] - ABOVE[0], c[2], c[1] - ABOVE[1]];
        if middle(corners)[1] < list[1] || self.spots.iter().any(|s| holds(corners, middle(s.corners)) || holds(s.corners, middle(corners))) {
            return;
        }
        let key = (first.key.0, u32::MAX, 0);
        self.spots.push(Spot { key, corners, card: false, next: false, deck: false });
    }
    pub fn of(places: &[Place]) -> Self {
        let mut s = Self::default();
        let full = |c: Corners| size(c)[0] >= 1900.0 && size(c)[1] >= 1060.0;
        let mut over: Vec<Corners> = Vec::new();
        let mut seen: Vec<&Place> = Vec::new();
        /* the full-screen button of a window is behind its other ones, in whichever order the game has them just now */
        let mut places: Vec<&Place> = places.iter().collect();
        places.sort_by_key(|p| (std::cmp::Reverse(p.layer), p.kind != Kind::Widget, p.kind == Kind::Button && full(p.corners)));
        for p in places {
            let whole = p.kind == Kind::Button && full(p.corners);
            if !whole && p.kind != Kind::Widget && over.iter().any(|&o| holds(o, middle(p.corners))) {
                continue;
            }
            match p.kind {
                Kind::Report => {}
                Kind::Button if whole => {
                    /* what is below cannot be touched; above it are the window's buttons, and those of the whole menu */
                    s.window = true;
                    seen.retain(|w| w.kind == Kind::Widget || w.layer == p.layer);
                    s.asks = seen.iter().any(|w| w.kind == Kind::Button);
                    s.anywhere = seen.is_empty();
                    break;
                }
                Kind::Area if full(p.corners) => {}
                Kind::Area | Kind::Button | Kind::Widget => {
                    over.push(p.corners);
                    seen.push(p);
                }
                Kind::Named => seen.push(p),
            }
        }
        /* what moves lists; the largest one is the list, a thin one its bar */
        let moves = |p: &Place| ["UIUtilDragController", QUESTS].iter().any(|n| p.name.starts_with(n));
        let wide = |c: Corners| size(c)[0].min(size(c)[1]) >= 30.0;
        let list = seen.iter().filter(|p| moves(p) && wide(p.corners)).max_by(|a, b| size(a.corners)[1].total_cmp(&size(b.corners)[1]));
        s.list = list.map(|p| p.corners);
        /* the quests of a place are over the map; the places below it are still there, and a touch on them only closes the list */
        s.quests = !s.window && list.is_some_and(|p| p.name.starts_with(QUESTS));
        let mut slots = Vec::new();
        for p in &seen {
            let c = p.corners;
            if moves(p) || !wide(c) {
                continue;
            }
            let shown = [c[0].max(0.0), c[1].max(0.0), c[2].min(SCREEN[0]), c[3].min(SCREEN[1])];
            if s.quests && size(c) == PLACE {
                continue;
            }
            let part = |i: usize| (size(shown)[i].max(0.0)) / size(c)[i];
            if part(0) * part(1) < 0.4 {
                continue;
            }
            /* a row of the list that is scrolled out of it */
            if s.list.is_some_and(|l| size(c)[0] > 0.6 * size(l)[0] && holds([l[0], 0.0, l[2], SCREEN[1]], middle(c)) && middle(shown)[1] < l[1]) {
                continue;
            }
            let spot = |corners, part, card| Spot { key: (p.area, p.id, part), corners, card, next: p.name.starts_with("tutorial_quest"), deck: p.name == "tutorial_deck" };
            /* the buttons of a window stick out of it a little */
            let around = |o: Corners| if p.kind == Kind::Widget { holds(c, middle(o)) && size(c)[1] > 2.0 * size(o)[1] } else { frames(c, o) };
            if seen.iter().any(|o| o.kind == p.kind && !moves(o) && wide(o.corners) && around(o.corners)) {
                if size(c)[0] >= 300.0 && size(c)[1] >= 500.0 && p.kind == Kind::Named {
                    slots.push(spot(shown, 0, false));
                }
                continue;
            }
            if p.kind == Kind::Named && strip(c) {
                let cards = (size(c)[0] / CARD_STEP) as u32;
                /* a card is there when it has its small button, at its lower right */
                let small = |o: &Place| size(o.corners)[0] < 100.0 && size(o.corners)[1] < 60.0;
                let about: Vec<[f32; 2]> = seen.iter().filter(|o| o.kind == Kind::Named && small(o)).map(|o| middle(o.corners)).collect();
                s.no_cards = true;
                for i in 0..cards {
                    let left = c[0] + 3.0 + CARD_STEP * i as f32;
                    let card = [left + 5.0, shown[1] + 6.0, left + CARD_STEP - 5.0, shown[3]];
                    if about.iter().any(|&at| holds([left, c[3] - 40.0, left + CARD_STEP, c[3] + 60.0], at)) {
                        s.no_cards = false;
                        s.spots.push(spot(card, 1 + i, true));
                    }
                }
                continue;
            }
            if s.spots.iter().any(|o| o.corners.iter().zip(shown).all(|(a, b)| (a - b).abs() < 5.0)) {
                continue;
            }
            s.spots.push(spot(shown, 0, false));
        }
        s.unlisted();
        /* during a story scene only "End Game" and the volume are left: a press goes to the scene, not to them */
        if !s.window && s.spots.iter().all(|s| corner(s.corners)) {
            s.spots.clear();
            s.anywhere = true;
        }
        if s.spots.iter().any(|s| s.card) {
            slots.sort_by(|a: &Spot, b| a.corners[0].total_cmp(&b.corners[0]));
            s.slots = slots;
        }
        s.back = s.leads_back();
        s
    }
    fn leads_back(&self) -> Option<Corners> {
        if self.window {
            /* its cross; else the left one of its buttons, which refuses. A window with one button is not left this way */
            let cross = |c: Corners| (size(c)[0] - size(c)[1]).abs() < 8.0 && size(c)[0] < 160.0 && c[1] < 400.0;
            let buttons = || self.spots.iter().map(|s| s.corners).filter(|c| c[1] > 500.0);
            let left = || buttons().min_by(|a, b| a[0].total_cmp(&b[0])).filter(|_| buttons().count() > 1);
            return self.spots.iter().map(|s| s.corners).find(|c| cross(*c)).or_else(left);
        }
        if self.quests {
            return Some(NOWHERE);
        }
        /* the arrow below "End Game", which itself is never pressed for the player */
        self.spots.iter().map(|s| s.corners).find(|c| c[0] <= 6.0 && (80.0..115.0).contains(&c[1]) && size(*c)[0] < 260.0)
    }
    /// The one that is nearest to where the player was.
    fn near(&self, [x, y]: [f32; 2]) -> Option<&Spot> {
        let far = |s: &Spot| (x - middle(s.corners)[0]).hypot(y - middle(s.corners)[1]);
        self.spots.iter().filter(|s| !corner(s.corners)).min_by(|a, b| far(a).total_cmp(&far(b)))
    }
    /// Where a new screen begins: the button that agrees, where the game itself would go, or the first large one of its list.
    fn first(&self) -> Option<&Spot> {
        if self.window {
            let low = self.spots.iter().filter(|s| s.corners[1] > 500.0);
            if self.asks {
                return low.min_by(|a, b| a.corners[0].total_cmp(&b.corners[0])).or(self.spots.first());
            }
            let low = low.max_by(|a, b| a.corners[0].total_cmp(&b.corners[0]));
            return low.or(self.spots.first());
        }
        /* never by itself: "End Game" */
        let good = || self.spots.iter().filter(|s| !corner(s.corners));
        let area = |s: &Spot| size(s.corners)[0] * size(s.corners)[1];
        let large = good().map(area).fold(0.0, f32::max);
        let tops = good().filter(|s| area(s) > 0.6 * large || s.card);
        let top = tops.min_by(|a, b| a.corners[1].total_cmp(&b.corners[1]).then(a.corners[0].total_cmp(&b.corners[0])));
        let deck = self.spots.iter().find(|s| s.deck && self.no_cards);
        self.spots.iter().find(|s| s.next).or(deck).or(self.spots.iter().find(|s| s.card)).or(top)
    }
}
/// The next one that way: near, and in line.
fn beside(spots: &[Spot], from: Corners, way: Direction) -> Option<&Spot> {
    let (axis, sign) = match way {
        Direction::Left => (0, -1.0),
        Direction::Right => (0, 1.0),
        Direction::Up => (1, -1.0),
        Direction::Down => (1, 1.0),
    };
    let far = |s: &&Spot| -> Option<f32> {
        let (a, b) = (middle(from), middle(s.corners));
        let ahead = (b[axis] - a[axis]) * sign;
        let side = 1 - axis;
        /* how far apart they are across the way: nothing when they overlap there */
        let apart = (s.corners[side] - from[side + 2]).max(from[side] - s.corners[side + 2]).max(0.0);
        let gap = if sign > 0.0 { s.corners[axis] - from[axis + 2] } else { from[axis] - s.corners[axis + 2] }.max(0.0);
        (ahead > 6.0 && ahead > 0.4 * apart && s.corners != from).then(|| gap + 0.25 * ahead + 2.2 * apart + 0.3 * (b[side] - a[side]).abs())
    };
    spots.iter().filter_map(|s| Some((far(&s)?, s))).min_by(|a, b| a.0.total_cmp(&b.0)).map(|(_, s)| s)
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Finger {
    Down([f32; 2]),
    Move([f32; 2]),
    Up([f32; 2]),
}
/// What the player asks with the gamepad in this step.
#[derive(Clone, Copy, Default)]
pub struct Asked {
    pub way: Option<Direction>,
    /// The button that agrees: it went down, it is held.
    pub press: bool,
    pub held: bool,
    pub back: bool,
    /// -1: to the buttons at the right edge and up there; 1: down.
    pub side: i32,
    /// The stick that scrolls: up is positive.
    pub scroll: f32,
    pub seconds: f32,
}
#[derive(Clone, Copy, Default, PartialEq, Debug)]
enum Doing {
    #[default]
    Nothing,
    /// The finger is down as long as the button.
    Pressing,
    /// A touch that lasts a moment, for "back".
    Tapping(f32),
    Scrolling,
    /// A card is under the finger, on its way to this slot; or to where it came from, to be left there.
    Carrying {
        slot: usize,
        from: [f32; 2],
        leave: bool,
        drop: bool,
    },
}
#[derive(Default)]
pub struct Focus {
    scene: Option<Scene>,
    at: Option<Spot>,
    /// The buttons of the last menu that had some.
    known: Vec<(u64, u32, u32)>,
    /// Where the player was last.
    near: [f32; 2],
    finger: [f32; 2],
    doing: Doing,
    /// The place of the map whose quests are open.
    place: Option<(u64, u32, u32)>,
    /// The player moved on this screen.
    chosen: bool,
    /// Where the next card is offered to go: the slot after the last one's.
    slot: usize,
    /// The gamepad was the last thing that was used.
    pub shown: bool,
}
/// Of a carried card, and of a list under the finger, in units of the screen a second.
const CARRY: f32 = 1500.0;
const SCROLL: f32 = 1300.0;
const TAP: f32 = 0.12;
impl Focus {
    /// The menus of the game are there, or not (None).
    pub fn see(&mut self, places: Option<&[Place]>) {
        let Some(places) = places else {
            (self.scene, self.at) = (None, None);
            return;
        };
        let scene = Scene::of(places);
        let window = self.scene.as_ref().is_some_and(|s| s.window);
        /* the pages at the right edge and the deck are in every menu: they tell nothing */
        let own: Vec<_> = scene.spots.iter().filter(|s| s.corners[0] < 1800.0 && !s.deck).map(|s| s.key).collect();
        let kept = own.iter().filter(|k| self.known.contains(k)).count();
        let same = self.at.as_ref().filter(|_| window == scene.window).and_then(|at| scene.spots.iter().find(|s| s.key == at.key));
        /* a button that went from a screen that stayed: its neighbour. Else the screen is a new one */
        let stayed = !scene.window && kept * 10 > own.len() * 7 && kept * 10 > self.known.len() * 6;
        let deck_came = self.scene.as_ref().is_some_and(|s| s.no_cards) && scene.spots.iter().any(|s| s.card);
        self.chosen &= (stayed || scene.window) && !deck_came;
        /* as long as the player did not choose, a menu that still slides in shows where it begins */
        let same = same.filter(|_| self.chosen);
        let quests = self.scene.as_ref().is_some_and(|s| s.quests);
        if scene.quests && !quests {
            self.place = self.at.as_ref().map(|s| s.key);
        }
        let place = self.place.filter(|_| quests && !scene.quests && !scene.window).and_then(|key| scene.spots.iter().find(|s| s.key == key));
        self.chosen |= place.is_some();
        let next = place.or(same).or_else(|| if stayed && self.chosen { scene.near(self.near) } else { scene.first() }).cloned();
        /* a window that closes gives the place below it back */
        if let Some(next) = next.as_ref().filter(|_| !scene.window) {
            self.near = middle(next.corners);
        }
        if !scene.window && !scene.spots.is_empty() {
            self.known = own;
        }
        if scene.slots.is_empty() && !scene.window {
            self.slot = 0;
        }
        (self.at, self.scene) = (next, Some(scene));
    }
    /// Where the deck's button is, when it can be pressed.
    pub fn deck(&self) -> Option<[f32; 2]> {
        let scene = self.scene.as_ref().filter(|s| !s.window)?;
        scene.spots.iter().find(|s| s.deck).map(|s| middle(s.corners))
    }
    pub fn ready(&self) -> bool {
        self.scene.is_some()
    }
    /// The frame to draw.
    pub fn frame(&self) -> Option<Corners> {
        let scene = self.scene.as_ref().filter(|_| self.shown)?;
        match self.doing {
            Doing::Carrying { slot, leave: false, .. } => scene.slots.get(slot).map(|s| s.corners),
            _ => self.at.as_ref().map(|s| s.corners),
        }
    }
    /// Where the finger is, while it carries a card.
    pub fn carried(&self) -> Option<[f32; 2]> {
        matches!(self.doing, Doing::Carrying { .. }).then_some(self.finger)
    }
    /// The finger lets go: the menus went, or something else has the gamepad.
    pub fn stop(&mut self) -> Option<Finger> {
        (std::mem::take(&mut self.doing) != Doing::Nothing).then_some(Finger::Up(self.finger))
    }
    fn down(&mut self, at: [f32; 2], doing: Doing) -> Option<Finger> {
        (self.finger, self.doing) = (at, doing);
        Some(Finger::Down(at))
    }
    pub fn step(&mut self, ask: Asked) -> Option<Finger> {
        let Some(scene) = &self.scene else { return self.stop() };
        let used = ask.way.is_some() || ask.press || ask.back || ask.side != 0 || ask.scroll != 0.0;
        let first = used && !self.shown;
        self.shown |= used;
        match self.doing {
            Doing::Pressing => (!ask.held).then(|| self.stop())?,
            Doing::Tapping(left) if left > 0.0 => {
                self.doing = Doing::Tapping(left - ask.seconds);
                None
            }
            Doing::Tapping(_) => self.stop(),
            Doing::Scrolling => {
                let list = scene.list.filter(|_| ask.scroll != 0.0);
                self.finger[1] += ask.scroll * SCROLL * ask.seconds;
                let inside = list.is_some_and(|l| holds([l[0], l[1].max(0.0) + 12.0, l[2], l[3].min(SCREEN[1]) - 12.0], self.finger));
                if inside { Some(Finger::Move(self.finger)) } else { self.stop() }
            }
            Doing::Carrying { mut slot, from, mut leave, mut drop } => {
                leave |= ask.back || scene.slots.is_empty();
                match ask.way {
                    Some(Direction::Left) if !drop => slot = slot.saturating_sub(1),
                    Some(Direction::Right) if !drop => slot = (slot + 1).min(scene.slots.len().saturating_sub(1)),
                    _ => {}
                }
                drop |= ask.press;
                let to = if leave { from } else { scene.slots.get(slot).map_or(from, |s| middle(s.corners)) };
                let [x, y] = [to[0] - self.finger[0], to[1] - self.finger[1]];
                let (far, step) = (x.hypot(y), CARRY * ask.seconds);
                self.doing = Doing::Carrying { slot, from, leave, drop };
                if far < 0.5 {
                    if drop && !leave {
                        self.slot = (slot + 1) % scene.slots.len().max(1);
                        /* and the next card is the one that is probably wanted now */
                        let after = |at: &Spot| scene.spots.iter().find(|s| s.card && s.key.1 == at.key.1 && s.key.2 == at.key.2 + 1).cloned();
                        if let Some(next) = self.at.as_ref().and_then(after) {
                            self.near = middle(next.corners);
                            self.at = Some(next);
                        }
                    }
                    return if leave || drop { self.stop() } else { Some(Finger::Move(self.finger)) };
                }
                let part = (step / far).min(1.0);
                self.finger = if part >= 1.0 { to } else { [self.finger[0] + x * part, self.finger[1] + y * part] };
                Some(Finger::Move(self.finger))
            }
            /* the first press only shows where the player is, where that is not plain */
            Doing::Nothing if first && ask.press && !scene.window && !scene.anywhere => None,
            Doing::Nothing if ask.back => {
                let at = middle(scene.back?);
                self.down(at, Doing::Tapping(TAP))
            }
            Doing::Nothing if ask.press && scene.anywhere => self.down(middle(FULL), Doing::Pressing),
            Doing::Nothing if ask.press => {
                let at = self.at.as_ref()?;
                let (from, card) = (middle(at.corners), at.card && !scene.slots.is_empty());
                let leave = false;
                self.down(from, if card { Doing::Carrying { slot: self.slot.min(scene.slots.len() - 1), from, leave, drop: false } } else { Doing::Pressing })
            }
            Doing::Nothing if ask.scroll != 0.0 => {
                let at = middle(scene.list.map(|l| [l[0], l[1], l[2], l[3].min(SCREEN[1])])?);
                self.down(at, Doing::Scrolling)
            }
            Doing::Nothing => {
                if ask.side != 0 {
                    self.to_side(ask.side);
                } else if let Some(way) = ask.way.filter(|_| !first) {
                    let next = self.at.as_ref().and_then(|at| beside(&scene.spots, at.corners, way)).cloned();
                    self.go(next);
                }
                None
            }
        }
    }
    fn go(&mut self, to: Option<Spot>) {
        if let Some(to) = to {
            if self.scene.as_ref().is_some_and(|s| !s.window) {
                self.near = middle(to.corners);
            }
            (self.at, self.chosen) = (Some(to), true);
        }
    }
    /// The column of the menu's pages at the right edge: into it, or one further in it.
    fn to_side(&mut self, by: i32) {
        let Some(scene) = &self.scene else { return };
        let mut pages: Vec<&Spot> = scene.spots.iter().filter(|s| s.corners[0] >= 1800.0 && (150.0..800.0).contains(&s.corners[1])).collect();
        pages.sort_by(|a, b| a.corners[1].total_cmp(&b.corners[1]));
        let now = self.at.as_ref().and_then(|at| pages.iter().position(|p| p.key == at.key));
        let next = match now {
            Some(i) => (i as i32 + by).rem_euclid(pages.len() as i32) as usize,
            None if by > 0 => 0,
            None => pages.len().saturating_sub(1),
        };
        self.go(pages.get(next).map(|p| (*p).clone()));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn place(kind: Kind, layer: u32, corners: [i32; 4], id: u32, name: &str) -> Place {
        Place { corners: corners.map(|c| c as f32), layer, kind, area: 1, id, name: name.into() }
    }
    fn chrome() -> Vec<Place> {
        vec![
            place(Kind::Button, 7, [-6, 5, 96, 75], 20, ""),
            place(Kind::Button, 6, [1841, 1009, 1921, 1073], 11, ""),
            place(Kind::Report, 0, [0, 0, 1920, 1080], 3, ""),
        ]
    }
    fn pages() -> Vec<Place> {
        (0..6).map(|i| place(Kind::Named, 0, [1814, 162 + 100 * i, 1914, 262 + 100 * i], 131 + i as u32, "")).collect()
    }
    /// The Terminal, as the game gave it.
    fn terminal() -> Vec<Place> {
        let mut all = chrome();
        all.extend([
            place(Kind::Named, 0, [1130, 209, 1806, 1080], 93, "UIUtilDragController_TouchLabel_93"),
            place(Kind::Named, 0, [1760, 247, 1782, 979], 92, "UIUtilDragController_TouchLabel_92"),
            place(Kind::Named, 0, [1189, 1012, 1737, 1142], 69, ""),
            place(Kind::Named, 0, [1189, 863, 1737, 993], 70, ""),
            place(Kind::Named, 0, [1192, 429, 1734, 603], 68, "tutorial_online"),
            place(Kind::Named, 0, [1669, 1020, 1819, 1074], 47, ""),
            place(Kind::Named, 0, [18, 825, 218, 1025], 48, "tutorial_deck"),
        ]);
        all.extend(pages());
        all
    }
    #[test]
    fn a_new_screen_begins_where_the_game_goes_next() {
        let mut f = Focus::default();
        f.see(Some(&terminal()));
        f.step(way(Direction::Down));
        f.step(way(Direction::Down));
        assert_eq!(at(&f), [1463.0, 750.0]);
        /* its explanation, closed again */
        f.see(Some(&window(terminal())));
        f.see(Some(&terminal()));
        assert_eq!(at(&f), [1463.0, 750.0]);
        /* the buttons go before the new ones come */
        let between: Vec<Place> = terminal().into_iter().filter(|p| ![68, 69, 70].contains(&p.id)).collect();
        f.see(Some(&between));
        f.see(Some(&quests()));
        assert_eq!(at(&f), [1463.0, 659.0]);
    }
    #[test]
    fn a_story_scene_gets_the_touch() {
        let mut f = Focus::default();
        f.see(Some(&terminal()));
        f.step(way(Direction::Down));
        f.see(Some(&chrome()));
        assert_eq!(f.frame(), None);
        let press = Asked { press: true, held: true, seconds: 0.016, ..Asked::default() };
        assert_eq!(f.step(press), Some(Finger::Down([960.0, 540.0])));
        assert_eq!(f.step(Asked::default()), Some(Finger::Up([960.0, 540.0])));
        f.see(Some(&quests()));
        assert_eq!(at(&f), [1463.0, 659.0]);
    }
    #[test]
    fn end_game_begins_at_no() {
        let buttons = [
            place(Kind::Button, 5, [0, 0, 1920, 1080], 14, ""),
            place(Kind::Button, 5, [1058, 774, 1366, 924], 17, ""),
            place(Kind::Button, 5, [554, 774, 862, 924], 19, ""),
            place(Kind::Button, 5, [1504, 157, 1624, 277], 21, ""),
        ];
        let (mut one, mut other) = (terminal(), terminal());
        one.splice(2..2, buttons.clone());
        other.splice(2..2, buttons.into_iter().rev());
        for places in [one, other] {
            let mut f = Focus::default();
            f.see(Some(&places));
            f.shown = true;
            assert_eq!(at(&f), [708.0, 849.0]);
            assert_eq!(f.step(Asked { back: true, seconds: 0.016, ..Asked::default() }), Some(Finger::Down([1564.0, 217.0])));
        }
    }
    /// A map, without and with the quests of a place.
    fn map(open: bool) -> Vec<Place> {
        let mut all = chrome();
        for (i, [x, y]) in [[215, 774], [220, 408], [1025, 478], [1468, 659], [374, 562], [1099, 218], [628, 690]].into_iter().enumerate() {
            all.push(place(Kind::Named, 0, [x, y, x + 300, y + 170], 338 + i as u32, ""));
        }
        all.push(place(Kind::Named, 0, [528, 293, 828, 463], 337, "tutorial_quest_spot"));
        if open {
            all.push(place(Kind::Named, 0, [1686, 310, 1748, 372], 305, ""));
            all.push(place(Kind::Named, 0, [1130, 209, 1806, 1080], 271, "CtrlUtilDrag_TouchLabel_271"));
            all.push(place(Kind::Named, 0, [1189, 244, 1737, 374], 273, "tutorial_quest_spot_banner"));
        }
        all.push(place(Kind::Named, 0, [-1, 90, 169, 160], 270, ""));
        all.push(place(Kind::Named, 0, [18, 825, 218, 1025], 48, "tutorial_deck"));
        all.extend(pages());
        all
    }
    #[test]
    fn the_quests_of_a_place() {
        let mut f = Focus::default();
        f.see(Some(&map(false)));
        assert_eq!(f.at.as_ref().map(|s| s.key.1), Some(337));
        f.step(way(Direction::Right));
        f.step(way(Direction::Right));
        let there = at(&f);
        assert_ne!(there, [678.0, 378.0]);
        f.see(Some(&map(true)));
        assert_eq!(at(&f), [1463.0, 309.0]);
        let Some(Finger::Down(p)) = f.step(Asked { back: true, seconds: 0.016, ..Asked::default() }) else { panic!() };
        assert!(map(false).iter().all(|m| size(m.corners) != PLACE || !holds(m.corners, p)));
        f.see(Some(&map(false)));
        assert_eq!(at(&f), there);
    }
    #[test]
    fn grand_order_is_there_though_the_game_does_not_list_it() {
        let has = |places: &[Place]| Scene::of(places).spots.iter().filter(|s| s.key.1 == u32::MAX).map(|s| s.corners).collect::<Vec<_>>();
        assert_eq!(has(&terminal()), [[1189.0, 660.0, 1737.0, 840.0]]);
        assert!(has(&window(terminal())).is_empty());
        /* the singularities, at any place of their list */
        for up in (0..400).step_by(5) {
            let moved = |p: Place| if p.corners[0] == 1189.0 { Place { corners: [p.corners[0], p.corners[1] - up as f32, p.corners[2], p.corners[3] - up as f32], ..p } } else { p };
            assert!(has(&quests().into_iter().map(moved).collect::<Vec<_>>()).is_empty(), "{up}");
        }
    }
    /// The list of singularities, as the game gave it.
    fn quests() -> Vec<Place> {
        let mut all = chrome();
        all.extend([
            place(Kind::Named, 0, [1189, 594, 1737, 724], 275, "tutorial_quest_singularity"),
            place(Kind::Named, 0, [1189, 244, 1737, 374], 273, ""),
            place(Kind::Named, 0, [1189, 419, 1737, 549], 274, ""),
            place(Kind::Named, 0, [-1, 90, 169, 160], 267, ""),
            place(Kind::Named, 0, [1130, 209, 1806, 759], 268, "UIUtilDragController_TouchLabel_268"),
            place(Kind::Named, 0, [18, 825, 218, 1025], 48, "tutorial_deck"),
            place(Kind::Area, 0, [0, 0, 1920, 1080], 1, ""),
        ]);
        all.extend(pages());
        all
    }
    fn formation() -> Vec<Place> {
        let mut all = chrome();
        for i in 0..3 {
            all.push(place(Kind::Named, 0, [202 + 480 * i, 100, 642 + 480 * i, 780], 1 + i as u32, ""));
            all.push(place(Kind::Named, 0, [203 + 480 * i, 178, 495 + 480 * i, 776], 4 + i as u32, ""));
            all.push(place(Kind::Named, 0, [507 + 480 * i, 111, 631 + 480 * i, 251], 25 + i as u32, ""));
        }
        all.push(place(Kind::Named, 0, [450, 790, 1850, 1020], 0, ""));
        all.extend((0..5).map(|i| place(Kind::Named, 0, [573 + 174 * i, 1013, 635 + 174 * i, 1061], 216 + i as u32, "")));
        all.push(place(Kind::Named, 0, [460, 1062, 1852, 1086], 55, ""));
        all.push(place(Kind::Named, 0, [1609, 609, 1801, 715], 105, "tutorial_formation_decision"));
        all
    }
    fn window(mut under: Vec<Place>) -> Vec<Place> {
        under.splice(
            2..2,
            [
                place(Kind::Widget, 4, [1504, 157, 1625, 278], 0, ""),
                place(Kind::Widget, 4, [806, 774, 1115, 925], 0, ""),
                place(Kind::Widget, 4, [313, 173, 1607, 907], 0, ""),
                place(Kind::Button, 4, [0, 0, 1920, 1080], 14, ""),
            ],
        );
        under
    }
    fn at(f: &Focus) -> [f32; 2] {
        middle(f.frame().expect("a frame"))
    }
    fn way(way: Direction) -> Asked {
        Asked { way: Some(way), seconds: 0.016, ..Asked::default() }
    }
    const PRESS: Asked = Asked { press: true, held: true, way: None, back: false, side: 0, scroll: 0.0, seconds: 0.016 };
    const REST: Asked = Asked { press: false, held: false, ..PRESS };

    #[test]
    fn begins_at_the_next_quest_and_goes_round() {
        let mut f = Focus::default();
        f.see(Some(&quests()));
        assert_eq!(f.frame(), None, "nothing is drawn before the gamepad is used");
        assert_eq!(f.step(PRESS), None);
        assert_eq!(at(&f), [1463.0, 659.0]);
        f.step(way(Direction::Up));
        assert_eq!(at(&f), [1463.0, 484.0]);
        f.step(way(Direction::Right));
        assert_eq!(at(&f)[0], 1864.0);
        f.step(way(Direction::Left));
        assert_eq!(at(&f)[0], 1463.0);
        assert_eq!(f.step(PRESS), Some(Finger::Down(at(&f))));
        assert_eq!(f.step(Asked { press: false, ..PRESS }), None);
        assert_eq!(f.step(REST), Some(Finger::Up(at(&f))));
    }
    #[test]
    fn every_button_can_be_reached() {
        for places in [quests(), formation()] {
            let mut f = Focus::default();
            f.see(Some(&places));
            f.shown = true;
            let spots = f.scene.as_ref().unwrap().spots.clone();
            let mut seen = vec![f.at.clone().unwrap()];
            let mut i = 0;
            while let Some(from) = seen.get(i).cloned() {
                for way in [Direction::Up, Direction::Down, Direction::Left, Direction::Right] {
                    if let Some(to) = beside(&spots, from.corners, way).filter(|to| !seen.contains(to)) {
                        seen.push(to.clone());
                    }
                }
                i += 1;
            }
            assert_eq!(seen.len(), spots.len());
        }
    }
    #[test]
    fn back_is_never_end_game() {
        let mut f = Focus::default();
        f.see(Some(&quests()));
        assert_eq!(f.step(Asked { back: true, ..REST }), Some(Finger::Down([84.5, 125.0])));
        let up = (0..20).find_map(|_| f.step(REST));
        assert_eq!(up, Some(Finger::Up([84.5, 125.0])));
        f.see(Some(&formation()));
        assert_eq!(f.step(Asked { back: true, ..REST }), None);
    }
    #[test]
    fn a_window_has_the_gamepad_alone() {
        let mut f = Focus::default();
        f.see(Some(&formation()));
        f.shown = true;
        f.see(Some(&window(formation())));
        assert_eq!(f.scene.as_ref().unwrap().spots.len(), 2);
        assert_eq!(f.scene.as_ref().unwrap().spots.iter().filter(|s| s.card).count(), 0);
        assert_eq!(at(&f), [960.5, 849.5]);
        assert!(matches!(f.step(Asked { back: true, ..REST }), Some(Finger::Down([x, _])) if x > 1500.0));
    }
    #[test]
    fn a_card_is_carried_to_a_slot() {
        let mut f = Focus::default();
        f.see(Some(&formation()));
        f.shown = true;
        assert_eq!(f.scene.as_ref().unwrap().spots.iter().filter(|s| s.card).count(), 5);
        assert!(f.at.as_ref().unwrap().card, "the first card is where it begins");
        let from = at(&f);
        assert_eq!(f.step(PRESS), Some(Finger::Down(from)));
        f.step(way(Direction::Right));
        let to = [902.0, 440.0];
        assert_eq!(at(&f), to);
        for _ in 0..60 {
            assert!(matches!(f.step(REST), Some(Finger::Move(_))));
        }
        assert_eq!(f.carried(), Some(to));
        assert_eq!(f.step(PRESS), Some(Finger::Up(to)));
        assert_eq!(f.carried(), None);
        let from = [from[0] + CARD_STEP, from[1]];
        assert_eq!(at(&f), from);
        /* the next one is offered the slot after it; and one that is not wanted after all goes back */
        f.step(PRESS);
        assert_eq!(at(&f), [1382.0, 440.0]);
        for _ in 0..9 {
            f.step(REST);
        }
        f.step(Asked { back: true, ..REST });
        assert_eq!((0..60).find_map(|_| f.step(REST).filter(|a| matches!(a, Finger::Up(_)))), Some(Finger::Up(from)));
    }
    /// The loot of a quest and the summoning after it, as the game gave them.
    #[test]
    fn the_results_go_on_with_the_button() {
        let whole = || vec![place(Kind::Report, 0, [0, 0, 1920, 1080], 26, ""), place(Kind::Named, 0, [0, 0, 1920, 1080], 4, "")];
        let mut f = Focus::default();
        f.see(Some(&whole()));
        assert_eq!(f.step(PRESS), None);
        f.step(REST);
        assert_eq!(f.step(PRESS), Some(Finger::Down([960.0, 540.0])));
        f.step(REST);
        let mut loot = whole();
        loot.extend([
            place(Kind::Named, 0, [1356, 185, 1528, 241], 1, ""),
            place(Kind::Named, 0, [1665, 764, 1837, 820], 3, ""),
            place(Kind::Named, 0, [1665, 709, 1837, 765], 2, ""),
            place(Kind::Named, 0, [1538, 960, 1846, 1060], 0, ""),
        ]);
        f.see(Some(&loot));
        assert_eq!(at(&f), [1692.0, 1010.0]);
        assert_eq!(f.step(PRESS), Some(Finger::Down([1692.0, 1010.0])));
        f.step(REST);
        f.see(Some(&[
            place(Kind::Button, 6, [1841, 1009, 1921, 1073], 29, ""),
            place(Kind::Report, 0, [0, 0, 1920, 1080], 30, ""),
            place(Kind::Named, 0, [160, 101, 324, 151], 187, ""),
            place(Kind::Named, 0, [-1, 90, 169, 160], 166, ""),
            place(Kind::Named, 0, [744, 664, 1176, 836], 146, ""),
        ]));
        assert_eq!(at(&f), [960.0, 750.0]);
    }
    #[test]
    fn the_stick_moves_the_list() {
        let mut f = Focus::default();
        f.see(Some(&quests()));
        let ask = Asked { scroll: -1.0, ..REST };
        assert!(matches!(f.step(ask), Some(Finger::Down(_))));
        assert!(matches!(f.step(ask), Some(Finger::Move([_, y])) if y < 484.0));
        assert!(matches!(f.step(REST), Some(Finger::Up(_))));
        /* and the finger lets go when the menus go */
        f.step(ask);
        f.see(None);
        assert!(matches!(f.step(ask), Some(Finger::Up(_))));
        assert_eq!(f.step(ask), None);
    }
}
