//! The battle tutorial shows the cabinet's lever and buttons. Beside it, this shows what the player really has: the buttons of
//! their gamepad, or their keys and mouse, as they are bound. The pictures are drawn here; none is the game's or a maker's.
use crate::{
    engine::{Layer, Picture},
    game_input::{Bindings, key_name, pad},
    gamepad::Family,
    ui_canvas::{Canvas, Font, Rect, rect, rgba},
};
use std::sync::atomic::{AtomicU32, AtomicU64, Ordering::Relaxed};

/* ---- where the tutorial is ---- */

static SEEN: AtomicU32 = AtomicU32::new(0);
static STATE: AtomicU64 = AtomicU64::new(0);
/// The game's tutorial ran once: its phase (1 explains, 3 is the lesson), its step and the seconds left.
pub fn lesson(phase: u32, step: u32, left: f32) {
    STATE.store(u64::from(left.to_bits()) << 32 | u64::from(step & 0xff) << 8 | u64::from(phase & 0xff), Relaxed);
    SEEN.fetch_add(1, Relaxed);
}
const EXPLAINS: u8 = 1;
const RUNS: u8 = 3;
/// The steps, as the game counts them.
const MOVE: u8 = 1;
const CAMERA: u8 = 2;
const DASH: u8 = 3;
const ATTACK: u8 = 5;
const CARDS: u8 = 6;
const TARGET: u8 = 7;
const GUARD: u8 = 8;
const EVADE: u8 = 10;
const SKILL: u8 = 11;
const NOBLE: u8 = 12;

/* ---- what to press ---- */

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Device {
    Keys,
    Pad(Family),
}
/// How a gamepad touches the screen, after the settings.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Pointing {
    /// While the left trigger is held.
    Hold,
    /// Back switches it on and off.
    Switch,
    No,
}
#[derive(Clone, PartialEq, Debug)]
enum Sign {
    Key(String),
    /// 0 left, 1 right, 2 middle.
    Mouse(u32),
    /// A bit of `pad`.
    Button(u32),
    Stick {
        right: bool,
        sideways: bool,
    },
    Plus,
    Or,
}
#[derive(PartialEq, Debug)]
struct Line {
    signs: Vec<Sign>,
    label: &'static str,
}
fn key(code: u16) -> Option<Sign> {
    let name = key_name(code.into())?;
    Some(match name {
        "mouse_right" => Sign::Mouse(1),
        "mouse_middle" => Sign::Mouse(2),
        "mouse_x1" => Sign::Key("Mouse 4".into()),
        "mouse_x2" => Sign::Key("Mouse 5".into()),
        _ => {
            let word = |w: &str| w[..1].to_uppercase() + &w[1..];
            Sign::Key(name.split('_').map(word).collect::<Vec<_>>().join(" "))
        }
    })
}
/// At most two ways to do the same.
fn either(signs: impl Iterator<Item = Sign>) -> Vec<Sign> {
    let mut out = Vec::new();
    for sign in signs.take(2) {
        if !out.is_empty() {
            out.push(Sign::Or);
        }
        out.push(sign);
    }
    if out.is_empty() { vec![Sign::Key("not set".into())] } else { out }
}
fn lines(step: u8, device: Device, b: &Bindings, pointing: Pointing) -> Vec<Line> {
    let line = |signs, label| Line { signs, label };
    let action = |a: usize| match device {
        Device::Keys => either(b.action_keys[a].iter().filter_map(|&k| key(k))),
        Device::Pad(_) => either((0..17).filter(|bit| b.action_pad[a] >> bit & 1 != 0).map(Sign::Button)),
    };
    let right = b.pad_move_stick != 0;
    let way = |sideways: bool| match device {
        Device::Keys => if sideways { &[2, 3][..] } else { &[0, 2, 1, 3] }.iter().filter_map(|&m: &usize| key(b.move_keys[m][0])).collect(),
        Device::Pad(_) => vec![Sign::Stick { right, sideways }],
    };
    let touch = |what| match (device, pointing) {
        (Device::Keys, _) => vec![line(vec![Sign::Mouse(0)], what)],
        (_, Pointing::Hold) => {
            let aim = vec![Sign::Button(pad::LEFT_TRIGGER.trailing_zeros()), Sign::Plus, Sign::Stick { right: !right, sideways: false }];
            vec![line(aim, "Hold, and aim"), line(vec![Sign::Button(0)], what)]
        }
        (_, Pointing::Switch) => {
            let aim = vec![Sign::Button(pad::BACK.trailing_zeros()), Sign::Or, Sign::Stick { right: false, sideways: false }];
            vec![line(aim, "Pointer on, then aim"), line(vec![Sign::Button(0)], what)]
        }
        (_, Pointing::No) => Vec::new(),
    };
    match step {
        MOVE => vec![line(way(false), "Move")],
        CAMERA => vec![line(action(4), "Turn the camera")],
        DASH => vec![line(way(false), "Move, and"), line(action(1), "hold to dash")],
        ATTACK => vec![line(action(0), "Attack, again for a combo")],
        CARDS => touch("Take a card"),
        TARGET => vec![line(action(2), "Change your target")],
        GUARD => vec![line(action(0), "Press or hold to guard")],
        EVADE => vec![line(way(true), "Left or right, and"), line(action(1), "tap to evade")],
        SKILL => touch("Use the skill"),
        NOBLE => vec![line(action(3), "Hold: Noble Phantasm")],
        _ => Vec::new(),
    }
}

/* ---- where it is shown ---- */

/// In the game's screen of 1920x1080: x, y, width, height.
type Place = [i32; 4];
/// Over the small picture of the cabinet's controls. It is there while a lesson runs, and free while Mash explains.
const SMALL: Place = [6, 304, 464, 224];
/// Mash stands higher in these steps.
const ABOVE: Place = [8, 66, 356, 224];
/// These lessons have their text where the others have the picture.
const BELOW: Place = [6, 496, 464, 224];
fn place(phase: u8, step: u8) -> Option<Place> {
    match (phase, step) {
        (EXPLAINS, CARDS | SKILL | NOBLE) => Some(ABOVE),
        (RUNS, CARDS | SKILL) => Some(BELOW),
        (EXPLAINS | RUNS, _) => Some(SMALL),
        _ => None,
    }
}

#[derive(Default)]
pub struct Hints {
    seen: u32,
    seen_at: u64,
    left: u32,
    left_at: u64,
    /// What is drawn.
    drawn: Option<(u8, Place, Device, Pointing, [u32; 2])>,
    fonts: Option<(f32, [Font<'static>; 2])>,
    picture: Picture,
}
impl Hints {
    /// Once per present. `view`: the size of the game's picture.
    pub fn present(&mut self, now: u64, view: [u32; 2], device: Device, bindings: &Bindings, pointing: Pointing) -> Option<Layer> {
        /* the tutorial tells its state in every pass: when it no longer does, it is over */
        const GONE: u64 = 300_000_000;
        let seen = SEEN.load(Relaxed);
        if seen != self.seen {
            (self.seen, self.seen_at) = (seen, now);
        }
        if seen == 0 || now.saturating_sub(self.seen_at) > GONE {
            return None;
        }
        let state = STATE.load(Relaxed);
        let (phase, step, left) = (state as u8, (state >> 8) as u8, (state >> 32) as u32);
        if left != self.left {
            (self.left, self.left_at) = (left, now);
        }
        /* the time stands still while the Noble Phantasm is shown: nothing is over that */
        if (phase, step) == (RUNS, NOBLE) && now.saturating_sub(self.left_at) > GONE {
            return None;
        }
        let place = place(phase, step)?;
        let at = [place[0] * view[0] as i32 / 1920, place[1] * view[1] as i32 / 1080];
        let wanted = (step, place, device, pointing, view);
        if self.drawn != Some(wanted) {
            self.drawn = Some(wanted);
            let u = view[1] as f32 / 1080.0;
            let lines = lines(step, device, bindings, pointing);
            let large = u * larger(&lines);
            if self.fonts.as_ref().is_none_or(|(of, _)| *of != large) {
                self.fonts = Some((large, fonts(large)));
            }
            let size = if lines.is_empty() { [0; 2] } else { [place[2], place[3]].map(|n| (n as f32 * u) as i32) };
            let canvas = self.picture.start(size[0], size[1]);
            if let (Some((_, fonts)), false) = (&self.fonts, lines.is_empty()) {
                Drawing { c: canvas, u: large, fonts, device }.panel(&lines);
            }
        }
        self.picture.at(at[0], at[1])
    }
}

/* ---- the pictures ---- */

const INK: [u32; 4] = [22, 24, 38, 255];
const PAPER: [u32; 4] = [238, 240, 246, 255];
const GOLD: [u32; 4] = [255, 208, 90, 255];
const BODY: [u32; 4] = [44, 49, 72, 255];
fn col([r, g, b, a]: [u32; 4]) -> u32 {
    rgba(r, g, b, a)
}
/// One line alone is drawn larger.
fn larger(lines: &[Line]) -> f32 {
    if lines.len() == 1 { 1.35 } else { 1.0 }
}
fn fonts(u: f32) -> [Font<'static>; 2] {
    [1.35, 1.0].map(|n: f32| Font::new((n * u * 1.5).max(0.6)))
}
struct Drawing<'a> {
    c: Canvas<'a>,
    /// Pixels of a unit of the game's screen.
    u: f32,
    fonts: &'a [Font<'static>; 2],
    device: Device,
}
/// The height of a sign, and the space between two.
const SIGN: f32 = 58.0;
const GAP: f32 = 10.0;
impl Drawing<'_> {
    fn px(&self, n: f32) -> i32 {
        (n * self.u).round() as i32
    }
    fn panel(&mut self, lines: &[Line]) {
        let u = self.u;
        let all = self.c.all();
        self.c.round(all, 16.0 * u, rgba(12, 16, 34, 238));
        self.c.frame(all, 16.0 * u, 3.0 * u, rgba(232, 196, 120, 255));
        let small = &self.fonts[1];
        let each = self.px(SIGN + 6.0) + small.cell_h;
        let space = (all.h - each * lines.len() as i32) / (lines.len() as i32 + 1);
        for (i, line) in (0..).zip(lines) {
            let y = space + i * (each + space);
            let width: i32 = line.signs.iter().map(|s| self.width(s)).sum::<i32>() + self.px(GAP) * (line.signs.len() as i32 - 1);
            let mut x = (all.w - width) / 2;
            for sign in &line.signs {
                let w = self.width(sign);
                self.sign(sign, rect(x, y, w, self.px(SIGN)));
                x += w + self.px(GAP);
            }
            let (label, w) = small.fit(line.label.as_bytes(), all.w - self.px(16.0), 60);
            self.c.text(small, (all.w - w) / 2, y + self.px(SIGN + 6.0), label, col(PAPER));
        }
    }
    /// The name on a button that has no picture of its own.
    fn label(&self, bit: u32) -> &'static str {
        const XBOX: [&str; 17] = ["A", "B", "X", "Y", "Back", "Guide", "Start", "L3", "R3", "LB", "RB", "Up", "Down", "Left", "Right", "LT", "RT"];
        const SONY: [&str; 17] = ["", "", "", "", "Share", "PS", "Options", "L3", "R3", "L1", "R1", "Up", "Down", "Left", "Right", "L2", "R2"];
        const NINTENDO: [&str; 17] = ["B", "A", "Y", "X", "-", "Home", "+", "LS", "RS", "L", "R", "Up", "Down", "Left", "Right", "ZL", "ZR"];
        let names = match self.device {
            Device::Pad(Family::PlayStation) => SONY,
            Device::Pad(Family::Nintendo) => NINTENDO,
            _ => XBOX,
        };
        names.get(bit as usize).copied().unwrap_or("?")
    }
    fn width(&self, sign: &Sign) -> i32 {
        let round = self.px(SIGN);
        let worded = |t: &str| round.max(self.fonts[0].width(t) + self.px(26.0));
        match sign {
            Sign::Key(name) => worded(name),
            Sign::Mouse(_) => self.px(44.0),
            Sign::Button(0..=3 | 7 | 8) | Sign::Stick { .. } => round,
            Sign::Button(bit) => worded(self.label(*bit)),
            Sign::Plus => self.px(26.0),
            Sign::Or => self.px(12.0),
        }
    }
    fn word(&mut self, area: Rect, text: &str, color: u32) {
        let font = &self.fonts[0];
        self.c.text(font, area.x + (area.w - font.width(text)) / 2, area.y + (area.h - font.cell_h) / 2, text, color);
    }
    fn sign(&mut self, sign: &Sign, area: Rect) {
        let u = self.u;
        let Rect { x, y, w, h } = area;
        let (cx, cy, r) = (x as f32 + w as f32 / 2.0, y as f32 + h as f32 / 2.0, h as f32 / 2.0);
        match sign {
            Sign::Key(name) => {
                self.c.round(area, 10.0 * u, rgba(150, 156, 176, 255));
                let top = rect(x, y, w, h - self.px(7.0));
                self.c.round(top, 10.0 * u, col(PAPER));
                self.c.frame(top, 10.0 * u, 2.0 * u, rgba(110, 116, 138, 255));
                self.word(top, name, col(INK));
            }
            Sign::Mouse(button) => {
                self.c.round(area, w as f32 / 2.0, col(PAPER));
                let half = y as f32 + h as f32 * 0.42;
                let lit = col(GOLD);
                if *button != 2 {
                    /* column by column, below the round top */
                    let radius = w as f32 / 2.0;
                    let first = if *button == 0 { 0 } else { w / 2 };
                    for i in first..first + w / 2 {
                        let off = i as f32 + 0.5 - radius;
                        let top = y + (radius - (radius * radius - off * off).max(0.0).sqrt()).ceil() as i32;
                        self.c.fill(rect(x + i, top, 1, half as i32 - top), lit);
                    }
                }
                let ink = col(INK);
                self.c.line([x as f32 + 1.0, half], [(x + w) as f32 - 1.0, half], 2.0 * u, ink);
                self.c.line([cx, y as f32 + 2.0], [cx, half], 2.0 * u, ink);
                let wheel = rect((cx - 4.0 * u) as i32, y + self.px(9.0), self.px(8.0).max(2), self.px(14.0).max(3));
                self.c.round(wheel, 4.0 * u, if *button == 2 { lit } else { ink });
                self.c.frame(area, w as f32 / 2.0, 2.5 * u, rgba(110, 116, 138, 255));
            }
            Sign::Stick { right, sideways } => {
                self.c.disc(cx, cy, r, col(BODY));
                self.c.ring(cx, cy, r, 2.5 * u, rgba(140, 146, 170, 255));
                self.c.disc(cx, cy, r * 0.52, rgba(196, 200, 214, 255));
                self.word(area, if *right { "R" } else { "L" }, col(INK));
                /* an arrow for each way */
                let ways: &[[f32; 2]] = if *sideways { &[[1.0, 0.0], [-1.0, 0.0]] } else { &[[1.0, 0.0], [-1.0, 0.0], [0.0, 1.0], [0.0, -1.0]] };
                for &[dx, dy] in ways {
                    let tip = [cx + dx * r * 0.86, cy + dy * r * 0.86];
                    let (back, side) = (r * 0.18, r * 0.2);
                    for s in [-1.0, 1.0] {
                        let end = [tip[0] - dx * back + dy * side * s, tip[1] - dy * back + dx * side * s];
                        self.c.line(tip, end, 4.0 * u, col(GOLD));
                    }
                }
            }
            Sign::Button(bit @ (7 | 8)) => {
                self.c.disc(cx, cy, r, col(BODY));
                self.c.ring(cx, cy, r, 4.0 * u, col(GOLD));
                self.c.disc(cx, cy, r * 0.72, rgba(196, 200, 214, 255));
                self.word(area, self.label(*bit), col(INK));
            }
            Sign::Button(bit @ 0..=3) => self.face(*bit, area, [cx, cy], r),
            Sign::Button(bit) => {
                let bar = rect(x, y + self.px(6.0), w, h - self.px(12.0));
                self.c.round(bar, 14.0 * u, col(BODY));
                self.c.frame(bar, 14.0 * u, 2.5 * u, rgba(170, 176, 198, 255));
                self.word(bar, self.label(*bit), col(PAPER));
            }
            Sign::Plus => {
                let half = w as f32 * 0.42;
                self.c.line([cx - half, cy], [cx + half, cy], 5.0 * u, col(GOLD));
                self.c.line([cx, cy - half], [cx, cy + half], 5.0 * u, col(GOLD));
            }
            Sign::Or => self.c.line([cx + 5.0 * u, cy - 16.0 * u], [cx - 5.0 * u, cy + 16.0 * u], 3.0 * u, rgba(160, 166, 184, 255)),
        }
    }
    fn face(&mut self, bit: u32, area: Rect, [cx, cy]: [f32; 2], r: f32) {
        let u = self.u;
        let sony = self.device == Device::Pad(Family::PlayStation);
        let color = match (self.device, bit) {
            (Device::Pad(Family::Nintendo), _) => [226, 230, 240, 255],
            (_, 0) if sony => [140, 176, 255, 255],
            (_, 1) if sony => [255, 116, 116, 255],
            (_, 2) if sony => [244, 150, 214, 255],
            (_, _) if sony => [96, 220, 176, 255],
            (_, 0) => [120, 214, 90, 255],
            (_, 1) => [244, 96, 84, 255],
            (_, 2) => [92, 160, 255, 255],
            _ => [250, 206, 72, 255],
        };
        let color = col(color);
        self.c.disc(cx, cy, r, col(BODY));
        self.c.ring(cx, cy, r, 4.0 * u, color);
        if !sony {
            return self.word(area, self.label(bit), color);
        }
        let (s, t) = (r * 0.4, 5.0 * u);
        let mut stroke = |from: [f32; 2], to: [f32; 2]| self.c.line([cx + from[0] * s, cy + from[1] * s], [cx + to[0] * s, cy + to[1] * s], t, color);
        match bit {
            0 => {
                stroke([-1.0, -1.0], [1.0, 1.0]);
                stroke([1.0, -1.0], [-1.0, 1.0]);
            }
            1 => self.c.ring(cx, cy, r * 0.5, t, color),
            _ => {
                let corners: &[[f32; 2]] =
                    if bit == 2 { &[[-1.0, -1.0], [1.0, -1.0], [1.0, 1.0], [-1.0, 1.0]] } else { &[[0.0, -1.15], [1.1, 0.8], [-1.1, 0.8]] };
                for (i, &from) in corners.iter().enumerate() {
                    stroke(from, corners[(i + 1) % corners.len()]);
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    const XBOX: Device = Device::Pad(Family::Xbox);
    #[test]
    fn the_keys_are_those_that_are_bound() {
        let b = Bindings::default();
        let name = |t: &str| Sign::Key(t.into());
        let of = |step, device| lines(step, device, &b, Pointing::Hold);
        assert_eq!(of(MOVE, Device::Keys)[0].signs, ["W", "A", "S", "D"].map(name));
        assert_eq!(of(ATTACK, Device::Keys)[0].signs, [Sign::Mouse(1), Sign::Or, name("E")]);
        assert_eq!(of(DASH, Device::Keys)[1].signs, [name("Left Shift")]);
        assert_eq!(of(ATTACK, XBOX)[0].signs, [Sign::Button(2), Sign::Or, Sign::Button(16)]);
        assert_eq!(of(CARDS, Device::Keys)[0].signs, [Sign::Mouse(0)]);
        assert_eq!(of(CARDS, XBOX)[0].signs[2], Sign::Stick { right: true, sideways: false });
        let other = b.parse(b"attack = none\npad.attack = b\npad.move = right_stick\nleft_side = 1").err();
        assert!(other.is_some());
        let other = b.parse(b"attack = none\npad.attack = b\npad.move = right_stick\n").ok().unwrap();
        assert_eq!(lines(GUARD, Device::Keys, &other, Pointing::No)[0].signs, [name("not set")]);
        assert_eq!(lines(GUARD, XBOX, &other, Pointing::No)[0].signs, [Sign::Button(1)]);
        assert_eq!(lines(SKILL, XBOX, &other, Pointing::Hold)[0].signs[2], Sign::Stick { right: false, sideways: false });
        assert!(lines(SKILL, XBOX, &other, Pointing::No).is_empty() && lines(4, XBOX, &b, Pointing::Hold).is_empty());
    }
    /// Every sign is inside the panel, in every size; `FGO_TEST_HINTS=<file>` gets all of them (1920 wide) to look at.
    #[test]
    fn everything_fits() {
        const DEVICES: [Device; 4] = [Device::Keys, XBOX, Device::Pad(Family::PlayStation), Device::Pad(Family::Nintendo)];
        const STEPS: [u8; 10] = [MOVE, CAMERA, DASH, ATTACK, CARDS, TARGET, GUARD, EVADE, SKILL, NOBLE];
        let b = Bindings::default();
        for height in [720.0, 800.0, 1080.0, 2160.0f32] {
            let u = height / 1080.0;
            let all_fonts = [1.0, 1.35].map(|n| fonts(u * n));
            let mut sheet = vec![0u32; 1920 * 2400];
            for (row, step) in STEPS.into_iter().enumerate() {
                for (column, device) in DEVICES.into_iter().enumerate() {
                    let place = place(EXPLAINS, step).unwrap();
                    let (w, h) = ((place[2] as f32 * u) as i32, (place[3] as f32 * u) as i32);
                    let mut px = Vec::new();
                    let lines = lines(step, device, &b, Pointing::Hold);
                    let fonts = &all_fonts[usize::from(lines.len() == 1)];
                    let mut d = Drawing { c: Canvas::over(&mut px, w, h), u: u * larger(&lines), fonts, device };
                    for line in &lines {
                        let wide: i32 = line.signs.iter().map(|s| d.width(s) + d.px(GAP)).sum();
                        assert!(wide <= w - 8, "{line:?} {device:?} {height}");
                        assert!(fonts[1].width(line.label) <= w - d.px(16.0), "{} {height}", line.label);
                    }
                    assert!(lines.len() as i32 * (d.px(SIGN + 6.0) + fonts[1].cell_h) <= h - 4, "{step} {height}");
                    d.panel(&lines);
                    if height == 1080.0 {
                        for y in 0..h as usize {
                            let at = (row * 240 + y) * 1920 + column * 480;
                            sheet[at..at + w as usize].copy_from_slice(&px[y * w as usize..][..w as usize]);
                        }
                    }
                }
            }
            if let (Ok(file), true) = (std::env::var("FGO_TEST_HINTS"), height == 1080.0) {
                std::fs::write(file, sheet.iter().flat_map(|p| p.to_le_bytes()).collect::<Vec<_>>()).unwrap();
            }
        }
    }
    #[test]
    fn it_is_there_while_the_tutorial_runs() {
        let b = Bindings::default();
        let mut h = Hints::default();
        let mut at = |now: u64| h.present(now * 1_000_000, [1280, 720], XBOX, &b, Pointing::Hold).map(|l| [l.x, l.y]);
        lesson(EXPLAINS.into(), MOVE.into(), 0.0);
        assert_eq!(at(1), Some([4, 202]));
        assert!(at(200).is_some() && at(400).is_none());
        lesson(2, MOVE.into(), 15.0);
        assert!(at(500).is_none());
        lesson(RUNS.into(), 4, 15.0);
        assert!(at(510).is_none());
        /* the Noble Phantasm: the time stands still */
        lesson(RUNS.into(), NOBLE.into(), 30.0);
        assert!(at(520).is_some());
        lesson(RUNS.into(), NOBLE.into(), 30.0);
        assert!(at(900).is_none());
        lesson(RUNS.into(), NOBLE.into(), 29.0);
        assert!(at(910).is_some());
    }
}
