//! The screen where the player chooses the cards that the machine reads at "Load Deck": every card of their Master with its
//! picture, for a gamepad, a keyboard, a mouse or a finger. The overlay owns it while it is open.
use crate::{
    card_box::{self, Choice, TRAY},
    card_master::{self, Print},
    card_pictures::{self, Image},
    engine::{Cue, Layer, POINTER_DOWN, POINTER_MOVE, POINTER_UP, Picture, Pointer},
    game_input::{Direction, Pad, Repeat, key, pad},
    local_master::Card,
    ui_canvas::{Canvas, Font, Rect, drawable, rect, rgba},
};
use std::{
    borrow::Cow,
    collections::{BTreeMap, HashMap},
    sync::mpsc::{Receiver, Sender, channel},
};

/// One picture to read: whose, and in which size.
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Wanted {
    number: u16,
    size: [usize; 2],
}
struct Job {
    wanted: Wanted,
    print: Print,
    table: Vec<u8>,
    archive: Vec<u8>,
}
/// Reads the pictures beside the game, so that it keeps its pace.
struct Reader {
    /// None: no thread could be started; the pictures are read at once.
    jobs: Option<Sender<Job>>,
    done: Receiver<(Wanted, Option<Image>)>,
    back: Sender<(Wanted, Option<Image>)>,
}
fn read(job: &Job) -> Option<Image> {
    let [w, h] = job.wanted.size;
    /* the small picture is 146 wide */
    card_pictures::decode(&job.print, &job.table, &job.archive, w > 150).map(|image| image.scaled(w, h))
}
impl Reader {
    fn new() -> Self {
        let (jobs, todo) = channel::<Job>();
        let (back, done) = channel();
        let answer = back.clone();
        let work = move || {
            for job in todo {
                if answer.send((job.wanted, read(&job))).is_err() {
                    break;
                }
            }
        };
        let started = std::thread::Builder::new().name("card pictures".into()).spawn(work).is_ok();
        Self { jobs: started.then_some(jobs), done, back }
    }
    fn ask(&self, job: Job) {
        if let Some(jobs) = &self.jobs {
            _ = jobs.send(job);
        } else {
            _ = self.back.send((job.wanted, read(&job)));
        }
    }
}

struct Tile {
    /// In the issue ledger.
    place: usize,
    print: Print,
}
#[derive(Clone, Copy, PartialEq, Eq)]
enum Target {
    Tab(usize),
    Tile(usize),
    Button(usize),
}
const TABS: [&str; 4] = ["All", "Servants", "Craft Essences", "In the deck"];
const BUTTONS: [&str; 3] = ["Done", "Newest", "Clear"];
const DONE: usize = 0;
const NEWEST: usize = 1;
const CLEAR: usize = 2;
const HINTS: [&str; 2] = [
    "Arrows  Move      Enter  Take / leave      Tab  Filter      N  Newest      C  Clear      Esc  Done",
    "D-pad  Move      A  Take / leave      LB / RB  Filter      Y  Newest      X  Clear      B  Done",
];
const GOLD: [u32; 4] = [232, 196, 120, 255];
const TEXT: [u32; 4] = [240, 240, 246, 255];
const DIM: [u32; 4] = [160, 166, 184, 255];
fn col([r, g, b, a]: [u32; 4]) -> u32 {
    rgba(r, g, b, a)
}

/// Where things are, in pixels of the screen.
#[derive(Clone, Copy)]
struct Layout {
    top: i32,
    bottom: i32,
    left: i32,
    columns: usize,
    tile: [i32; 2],
    step: [i32; 2],
    detail: Rect,
}

pub struct Cards {
    tiles: Vec<Tile>,
    issued: usize,
    /// By place.
    chosen: Vec<bool>,
    /// Something was changed since the choice was read.
    changed: bool,
    /// Left to the game.
    automatic: bool,
    tab: usize,
    /// In `shown`.
    focus: usize,
    /// The tiles of the tab.
    shown: Vec<usize>,
    scroll: i32,
    status: String,
    status_until: u64,
    now: u64,
    repeat: Repeat,
    pad_input: bool,
    /// A finger or the mouse: where it went down, the scroll then, and whether it has moved.
    held: Option<([i32; 2], i32, bool)>,

    reader: Reader,
    pictures: HashMap<Wanted, Option<Image>>,
    waiting: usize,
    view: [u32; 2],
    k: f32,
    fonts: [Font<'static>; 2],
    picture: Picture,
    dirty: bool,
    drawn: u64,
    /// Pictures came that are not drawn yet.
    late: bool,
    hits: Vec<(Rect, Target)>,
    pub cues: Vec<Cue>,
    /// The player is done.
    pub closed: bool,
}

/// "[Servant] EMIYA / Archer (Ascension 0 Normal)": without what the picture and the lines below it say.
fn short_name(print: &Print) -> &str {
    let name = print.name.split_once([']', '】']).map_or(&print.name[..], |(_, name)| name.trim());
    let end = name.rfind(['(', '（']).filter(|&at| at > 0).unwrap_or(name.len());
    name[..end].trim()
}
fn name(print: &Print) -> Cow<'_, str> {
    let short = short_name(print);
    /* the overlay's font has only the common characters of a Japanese table; the picture says the name too */
    if !short.is_empty() && drawable(short) {
        return short.replace(['@', '＠'], " / ").into();
    }
    format!("{} {}", if print.kind == 1 { "Servant" } else { "Craft Essence" }, print.id).into()
}
fn details(print: &Print) -> String {
    let what = if print.kind == 1 { format!("Servant  ·  Ascension {}", print.limit) } else { "Craft Essence".into() };
    if print.holo != 0 { what + "  ·  Foil" } else { what }
}

impl Cards {
    /// None: nobody plays, or the Master has no card yet.
    pub fn open() -> Option<Self> {
        let (cards, tray) = card_box::cards()?;
        let archive = card_box::read(&card_master::PATH.to_string_lossy(), card_master::MOST_BYTES)?;
        Self::new(&cards, &tray, &card_master::read_prints(&archive)?)
    }
    fn new(cards: &[Card], tray: &[usize], prints: &BTreeMap<u16, Print>) -> Option<Self> {
        let print = |c: &Card| prints.get(&c.word0).cloned().unwrap_or(Print { number: c.word0, kind: 2, ..Print::default() });
        let mut tiles: Vec<_> = cards.iter().enumerate().map(|(place, card)| Tile { place, print: print(card) }).collect();
        /* Servants first, the newest of each first */
        tiles.sort_by_key(|t| (t.print.kind != 1, std::cmp::Reverse(t.place)));
        let mut c = Self {
            issued: cards.len(),
            chosen: (0..cards.len()).map(|i| tray.contains(&i)).collect(),
            changed: false,
            automatic: false,
            tab: 0,
            focus: 0,
            shown: Vec::new(),
            scroll: 0,
            status: String::new(),
            status_until: 0,
            now: 0,
            repeat: Repeat::default(),
            pad_input: false,
            held: None,
            reader: Reader::new(),
            pictures: HashMap::new(),
            waiting: 0,
            view: [0; 2],
            k: 0.0,
            fonts: Default::default(),
            picture: Picture::default(),
            dirty: true,
            drawn: 0,
            late: false,
            hits: Vec::new(),
            cues: vec![Cue::Open],
            closed: false,
            tiles,
        };
        c.filter();
        (!c.tiles.is_empty()).then_some(c)
    }

    /* ---- what the player does ---- */

    fn count(&self) -> usize {
        self.chosen.iter().filter(|&&c| c).count()
    }
    fn filter(&mut self) {
        let fits = |t: &Tile| match self.tab {
            1 => t.print.kind == 1,
            2 => t.print.kind == 2,
            3 => self.chosen[t.place],
            _ => true,
        };
        self.shown = (0..self.tiles.len()).filter(|&i| fits(&self.tiles[i])).collect();
        (self.focus, self.scroll, self.dirty) = (0, 0, true);
    }
    fn turn_to(&mut self, tab: usize) {
        if tab != self.tab {
            self.tab = tab;
            self.filter();
            self.cues.push(Cue::Move);
        }
    }
    fn turn(&mut self, by: usize) {
        self.turn_to((self.tab + by) % TABS.len());
    }
    fn say(&mut self, status: impl Into<String>) {
        (self.status, self.status_until, self.dirty) = (status.into(), self.now + 5_000_000_000, true);
    }
    fn walk(&mut self, to: Direction) {
        let (columns, count) = (self.layout().columns, self.shown.len());
        let next = match to {
            Direction::Left => self.focus.checked_sub(1),
            Direction::Right => Some(self.focus + 1),
            Direction::Up => self.focus.checked_sub(columns),
            /* the last row may be shorter */
            Direction::Down if self.focus / columns < count.saturating_sub(1) / columns => Some((self.focus + columns).min(count - 1)),
            Direction::Down => None,
        };
        if let Some(next) = next.filter(|&n| n < count) {
            (self.focus, self.dirty) = (next, true);
            self.cues.push(Cue::Move);
            self.follow();
        }
    }
    /// The scroll moves as far as the focus needs.
    fn follow(&mut self) {
        let l = self.layout();
        let top = (self.focus / l.columns) as i32 * l.step[1];
        let room = l.bottom - l.top;
        self.scroll = self.scroll.min(top).max(top + l.step[1] - room);
        self.bound();
    }
    fn bound(&mut self) {
        let l = self.layout();
        let all = self.shown.len().div_ceil(l.columns) as i32 * l.step[1];
        self.scroll = self.scroll.min(all - (l.bottom - l.top)).max(0);
    }
    fn toggle(&mut self) {
        let Some(&tile) = self.shown.get(self.focus) else { return };
        let place = self.tiles[tile].place;
        if !self.chosen[place] && self.count() >= TRAY {
            self.cues.push(Cue::Error);
            return self.say(format!("The machine holds {TRAY} cards: leave one out first."));
        }
        self.chosen[place] = !self.chosen[place];
        self.status.clear();
        (self.changed, self.automatic, self.dirty) = (true, false, true);
        self.cues.push(Cue::Change);
    }
    fn press(&mut self, button: usize) {
        match button {
            DONE => return self.close(),
            NEWEST => {
                self.chosen.fill(false);
                if let Some((cards, _)) = card_box::cards() {
                    card_box::tray(&cards, None).into_iter().filter(|&i| i < self.issued).for_each(|i| self.chosen[i] = true);
                }
                self.automatic = true;
                self.say("Left to the game: Mash and your newest cards.");
            }
            CLEAR => {
                self.chosen.fill(false);
                self.automatic = false;
                self.say("No card in the deck: take the ones you want.");
            }
            _ => return,
        }
        (self.changed, self.dirty) = (true, true);
        if self.tab == 3 {
            self.filter();
        }
        self.cues.push(Cue::Confirm);
    }
    /// What the player chose; with nothing taken it is left to the game.
    fn choice(&self) -> Choice {
        let places = (0..self.issued).filter(|&i| self.chosen[i] && !self.automatic).map(|i| i as u16);
        Choice { known: self.issued as u16, places: places.collect() }
    }
    fn close(&mut self) {
        if self.changed && !card_box::choose(&self.choice()) {
            self.changed = false;
            self.cues.push(Cue::Error);
            return self.say("The choice could not be saved.");
        }
        self.cues.push(Cue::Close);
        self.closed = true;
    }
    /// What the player reads once the screen is closed. None: nothing was changed.
    pub fn farewell(&self) -> Option<String> {
        let chosen = self.count();
        self.changed.then(|| match chosen {
            0 => "No card was taken: the newest are used. Load Deck reads them.".into(),
            1 => "1 card in the deck: Load Deck reads it.".into(),
            _ => format!("{chosen} cards in the deck: Load Deck reads them."),
        })
    }

    /* ---- input ---- */

    pub fn key(&mut self, code: u32) {
        self.pad_input = false;
        self.dirty = true;
        match code {
            key::ESCAPE => self.close(),
            key::UP => self.walk(Direction::Up),
            key::DOWN => self.walk(Direction::Down),
            key::LEFT => self.walk(Direction::Left),
            key::RIGHT => self.walk(Direction::Right),
            key::ENTER | key::KP_ENTER | key::SPACE => self.toggle(),
            key::TAB | key::PAGE_DOWN => self.turn(1),
            key::PAGE_UP => self.turn(TABS.len() - 1),
            key::N => self.press(NEWEST),
            key::C => self.press(CLEAR),
            _ => {}
        }
    }
    pub fn pad(&mut self, now: u64, pad: &Pad, pressed: u32) {
        self.now = now;
        if pressed != 0 && !self.pad_input {
            (self.pad_input, self.dirty) = (true, true);
        }
        let hit = |button| pressed & button != 0;
        if hit(pad::B) || hit(pad::START) {
            return self.close();
        }
        if hit(pad::A) {
            self.toggle();
        }
        if hit(pad::Y) {
            self.press(NEWEST);
        }
        if hit(pad::X) {
            self.press(CLEAR);
        }
        if hit(pad::LEFT_SHOULDER) {
            self.turn(TABS.len() - 1);
        }
        if hit(pad::RIGHT_SHOULDER) {
            self.turn(1);
        }
        if let Some(to) = self.repeat.step(now, pad.direction(), 90_000_000) {
            (self.pad_input, self.dirty) = (true, true);
            self.walk(to);
        }
    }
    pub fn pointer(&mut self, e: Pointer) {
        if self.view.contains(&0) {
            return;
        }
        let at @ [x, y] = e.pixel(self.view);
        match (e.kind, self.held) {
            (POINTER_DOWN, _) => self.held = Some((at, self.scroll, false)),
            (POINTER_MOVE, Some((from, scroll, moved))) => {
                let by = from[1] - y;
                if moved || by.abs() as f32 > 12.0 * self.k {
                    self.held = Some((from, scroll, true));
                    self.scroll = scroll + by;
                    self.bound();
                    self.dirty = true;
                }
            }
            (POINTER_UP, Some((_, _, false))) => {
                self.held = None;
                /* what was drawn last is on top */
                let inside = |r: &Rect| x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
                match self.hits.iter().rev().find(|(r, _)| inside(r)).map(|(_, t)| *t) {
                    Some(Target::Tab(tab)) => self.turn_to(tab),
                    Some(Target::Button(button)) => self.press(button),
                    Some(Target::Tile(i)) => {
                        self.focus = i;
                        self.toggle();
                    }
                    None => {}
                }
                (self.pad_input, self.dirty) = (false, true);
            }
            (POINTER_MOVE, None) => {}
            _ => self.held = None,
        }
    }

    /* ---- pictures and drawing ---- */

    fn s(&self, n: f32) -> i32 {
        (n * self.k).round() as i32
    }
    fn layout(&self) -> Layout {
        let [w, h] = self.view.map(|n| n as i32);
        let s = |n: f32| self.s(n);
        let (top, bottom, left) = (s(112.0), h - s(44.0), s(28.0));
        /* the large picture takes what the height leaves it, and at most a third of the width */
        let detail_h = (bottom - top - s(76.0)).max(1);
        let detail_w = (detail_h * 640 / 1014).min(w * 3 / 10).max(1);
        let detail = rect(w - s(28.0) - detail_w, top + s(4.0), detail_w, detail_w * 1014 / 640);
        let room = (detail.x - s(24.0) - left).max(1);
        let gap = s(10.0).max(1);
        let columns = ((room + gap) / (s(116.0) + gap)).max(1);
        let tile_w = ((room + gap) / columns - gap).max(1);
        let tile = [tile_w, (tile_w * 230 / 146).max(1)];
        Layout { top, bottom, left, columns: columns as usize, tile, step: [tile[0] + gap, tile[1] + gap], detail }
    }
    fn wanted(&self, shown: usize, [w, h]: [i32; 2]) -> Option<Wanted> {
        let tile = &self.tiles[*self.shown.get(shown)?];
        Some(Wanted { number: tile.print.number, size: [w as usize, h as usize] })
    }
    fn visible(&self, l: &Layout) -> std::ops::Range<usize> {
        let first = (self.scroll / l.step[1]).max(0) as usize * l.columns;
        let end = ((self.scroll + l.bottom - l.top) / l.step[1] + 1).max(0) as usize * l.columns;
        first.min(self.shown.len())..end.min(self.shown.len())
    }
    /// Asks for one missing picture of those that are seen: the card in focus first.
    fn ask(&mut self) {
        const TOGETHER: usize = 3;
        if self.waiting >= TOGETHER {
            return;
        }
        let l = self.layout();
        let large = self.wanted(self.focus, [l.detail.w, l.detail.h]);
        let small = self.visible(&l).filter_map(|i| self.wanted(i, l.tile));
        let Some(wanted) = large.into_iter().chain(small).find(|w| !self.pictures.contains_key(w)) else { return };
        let Some(print) = self.tiles.iter().map(|t| &t.print).find(|p| p.number == wanted.number).cloned() else { return };
        self.pictures.insert(wanted, None);
        let [table, archive] = card_pictures::paths(&print);
        let files = card_box::read(&table, 1 << 20).zip(card_box::read(&archive, card_pictures::MOST_BYTES));
        if let Some((table, archive)) = files {
            self.waiting += 1;
            self.reader.ask(Job { wanted, print, table, archive });
        }
    }
    /// Once per present.
    pub fn present(&mut self, now: u64, view: [u32; 2], k: f32) -> Option<Layer> {
        self.now = now;
        if view != self.view || k != self.k {
            (self.view, self.k, self.dirty) = (view, k, true);
            self.fonts = [1.35, 1.0].map(|n: f32| Font::new(n * k));
            self.pictures.clear();
            self.follow();
        }
        let mut arrived = false;
        while let Ok((wanted, image)) = self.reader.done.try_recv() {
            self.waiting = self.waiting.saturating_sub(1);
            arrived |= image.is_some();
            if let Some(place) = self.pictures.get_mut(&wanted) {
                *place = image;
            }
        }
        self.ask();
        if self.status_until != 0 && now >= self.status_until {
            self.status.clear();
            (self.status_until, self.dirty) = (0, true);
        }
        /* pictures that arrive one after the other are drawn together */
        const PAUSE: u64 = 60_000_000;
        self.late |= arrived;
        if self.dirty || self.late && now.saturating_sub(self.drawn) >= PAUSE {
            (self.dirty, self.late, self.drawn) = (false, false, now);
            let mut picture = std::mem::take(&mut self.picture);
            self.hits = self.draw(picture.start(view[0] as i32, view[1] as i32));
            self.picture = picture;
        }
        self.picture.at(0, 0)
    }
    fn draw(&self, mut c: Canvas) -> Vec<(Rect, Target)> {
        let l = self.layout();
        let k = self.k;
        let [head, body] = &self.fonts;
        let mut hits = Vec::new();
        let back = rgba(12, 15, 30, 255);
        c.clear(back);
        /* the cards, then what covers their ends */
        for i in self.visible(&l) {
            let (row, column) = ((i / l.columns) as i32, (i % l.columns) as i32);
            let area = rect(l.left + column * l.step[0], l.top + row * l.step[1] - self.scroll, l.tile[0], l.tile[1]);
            self.draw_tile(&mut c, area, i, &mut hits);
        }
        c.fill(rect(0, 0, c.w, l.top - self.s(6.0)), back);
        c.fill(rect(0, l.bottom, c.w, c.h - l.bottom), back);
        if self.shown.is_empty() {
            c.text(body, l.left, l.top + self.s(20.0), "No card here.", col(DIM));
        }
        let rows = self.shown.len().div_ceil(l.columns) as i32 * l.step[1];
        let room = l.bottom - l.top;
        if rows > room {
            let (x, long) = (l.detail.x - self.s(16.0), (room * room / rows).max(self.s(24.0)));
            c.round(rect(x, l.top, self.s(4.0), room), 2.0 * k, rgba(255, 255, 255, 30));
            c.round(rect(x, l.top + (room - long) * self.scroll / (rows - room), self.s(4.0), long), 2.0 * k, col(GOLD));
        }
        /* above them */
        let y = self.s(18.0);
        let title = c.text(head, l.left, y, "Cards of your deck", col(GOLD));
        let count = self.count();
        let full = if count >= TRAY { GOLD } else { TEXT };
        c.text(head, l.left + title + self.s(24.0), y, format!("{count} / {TRAY}"), col(full));
        let mut x = c.w - self.s(28.0);
        for (b, label) in BUTTONS.into_iter().enumerate() {
            let w = body.width(label) + self.s(32.0);
            x -= w;
            self.draw_button(&mut c, rect(x, self.s(14.0), w, self.s(32.0)), label, b == DONE);
            hits.push((rect(x, self.s(14.0), w, self.s(32.0)), Target::Button(b)));
            x -= self.s(8.0);
        }
        let mut x = l.left;
        for (t, label) in TABS.into_iter().enumerate() {
            let area = rect(x, self.s(60.0), body.width(label) + self.s(32.0), self.s(32.0));
            self.draw_button(&mut c, area, label, t == self.tab);
            hits.push((area, Target::Tab(t)));
            x += area.w + self.s(8.0);
        }
        /* below them */
        let y = l.bottom + (c.h - l.bottom - body.cell_h) / 2;
        let (line, color) = if self.status.is_empty() { (HINTS[usize::from(self.pad_input)], DIM) } else { (&self.status[..], GOLD) };
        c.text(body, l.left, y, body.fit(line.as_bytes(), c.w - 2 * l.left, 300).0, col(color));
        self.draw_detail(&mut c, &l);
        hits
    }
    fn draw_button(&self, c: &mut Canvas, area: Rect, label: &str, on: bool) {
        let font = &self.fonts[1];
        c.round(area, 8.0 * self.k, if on { rgba(214, 172, 92, 255) } else { rgba(30, 36, 62, 255) });
        c.frame(area, 8.0 * self.k, 1.2 * self.k, rgba(232, 196, 120, if on { 255 } else { 110 }));
        let at = (area.x + (area.w - font.width(label)) / 2, area.y + (area.h - font.cell_h) / 2);
        c.text(font, at.0, at.1, label, if on { rgba(24, 18, 10, 255) } else { col(TEXT) });
    }
    fn draw_tile(&self, c: &mut Canvas, area: Rect, i: usize, hits: &mut Vec<(Rect, Target)>) {
        let k = self.k;
        let tile = &self.tiles[self.shown[i]];
        let chosen = self.chosen[tile.place];
        match self.wanted(i, [area.w, area.h]).and_then(|w| self.pictures.get(&w)) {
            Some(Some(image)) => c.image(area.x, area.y, image.w as i32, &image.px, if chosen { 256 } else { 104 }),
            _ => {
                c.fill(area, rgba(28, 34, 58, 255));
                let font = &self.fonts[1];
                let label = font.fit(name(&tile.print).as_bytes(), area.w - self.s(8.0), 60).0;
                c.text(font, area.x + self.s(4.0), area.y + (area.h - font.cell_h) / 2, label, col(DIM));
            }
        }
        if chosen {
            let (r, edge) = (11.0 * k, 7.0 * k);
            let (cx, cy) = ((area.x + area.w) as f32 - r - edge, area.y as f32 + r + edge);
            c.disc(cx, cy, r + 2.0 * k, rgba(20, 16, 8, 230));
            c.disc(cx, cy, r, rgba(232, 190, 96, 255));
            let ink = rgba(24, 18, 10, 255);
            c.line([cx - 5.0 * k, cy], [cx - 1.5 * k, cy + 4.0 * k], 2.6 * k, ink);
            c.line([cx - 1.5 * k, cy + 4.0 * k], [cx + 5.5 * k, cy - 4.5 * k], 2.6 * k, ink);
        }
        if i == self.focus {
            let e = self.s(4.0);
            let around = rect(area.x - e, area.y - e, area.w + 2 * e, area.h + 2 * e);
            c.frame(around, 5.0 * k, 4.0 * k, rgba(255, 224, 140, 255));
        }
        hits.push((area, Target::Tile(i)));
    }
    fn draw_detail(&self, c: &mut Canvas, l: &Layout) {
        let Some(&tile) = self.shown.get(self.focus) else { return };
        let tile = &self.tiles[tile];
        let area = l.detail;
        match self.wanted(self.focus, [area.w, area.h]).and_then(|w| self.pictures.get(&w)) {
            Some(Some(image)) => c.image(area.x, area.y, image.w as i32, &image.px, 256),
            _ => c.fill(area, rgba(22, 27, 48, 255)),
        }
        let body = &self.fonts[1];
        let mut y = area.y + area.h + self.s(8.0);
        let state = if self.chosen[tile.place] { ("In the deck", GOLD) } else { ("Left out", DIM) };
        for (line, color) in [(&*name(&tile.print), TEXT), (&details(&tile.print), DIM), state] {
            c.text(body, area.x, y, body.fit(line.as_bytes(), area.w, 160).0, col(color));
            y += body.cell_h + self.s(4.0);
        }
    }
    /// What it shows, for tests.
    pub fn describe(&self) -> String {
        let name = self.shown.get(self.focus).map_or("".into(), |&t| name(&self.tiles[t].print));
        let there = self.pictures.values().flatten().count();
        format!("cards tab={} focus={}/{} \"{name}\" chosen={}/{} pictures={there}", TABS[self.tab], self.focus, self.shown.len(), self.count(), self.issued)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const VIEW: [u32; 2] = [1280, 720];
    fn made(count: u16) -> Cards {
        let cards: Vec<_> = (1..=count).map(|word0| Card { word0, word1: 0 }).collect();
        let print = |n: u16| Print { number: n, kind: 1 + n % 2, id: n, name: format!("[Servant] No. {n} (Ascension 0 Normal)"), ..Print::default() };
        let tray = card_box::tray(&cards, None);
        let mut c = Cards::new(&cards, &tray, &(1..=count).map(|n| (n, print(n))).collect()).unwrap();
        assert!(c.present(1, VIEW, 1.0).is_some());
        c
    }
    fn press(c: &mut Cards, button: u32) {
        c.pad(2, &Pad { connected: 1, buttons: button, ..Pad::default() }, button);
        c.pad(3, &Pad { connected: 1, ..Pad::default() }, 0);
    }

    #[test]
    fn the_tray_is_never_too_full() {
        let mut c = made(40);
        assert_eq!((c.count(), c.shown.len()), (TRAY, 40));
        let left_out = c.shown.iter().position(|&t| !c.chosen[c.tiles[t].place]).unwrap();
        while c.focus < left_out {
            press(&mut c, pad::RIGHT);
        }
        press(&mut c, pad::A);
        assert!(c.count() == TRAY && !c.changed && c.status.contains("30"));
        press(&mut c, pad::X);
        assert!(c.count() == 0 && c.choice().places.is_empty());
        press(&mut c, pad::A);
        assert_eq!(c.choice(), Choice { known: 40, places: vec![c.tiles[c.shown[c.focus]].place as u16] });
        assert_eq!(c.farewell().unwrap(), "1 card in the deck: Load Deck reads it.");
    }
    #[test]
    fn the_focus_stays_on_the_cards_and_in_sight() {
        let mut c = made(41);
        let columns = c.layout().columns;
        for _ in 0..30 {
            press(&mut c, pad::DOWN);
            let l = c.layout();
            let y = (c.focus / columns) as i32 * l.step[1] - c.scroll;
            assert!(y >= 0 && y + l.tile[1] <= l.bottom - l.top, "{y}");
        }
        assert_eq!(c.focus / columns, 40 / columns);
        for _ in 0..columns {
            press(&mut c, pad::RIGHT);
        }
        assert_eq!(c.focus, 40);
        for _ in 0..30 {
            press(&mut c, pad::UP);
        }
        assert!(c.focus < columns && c.scroll == 0);
        for (tab, count) in [(1, 20), (2, 21), (3, 30), (0, 41)] {
            press(&mut c, pad::RIGHT_SHOULDER);
            assert_eq!((c.tab, c.shown.len(), c.focus), (tab, count, 0));
        }
    }
    #[test]
    fn a_finger_takes_scrolls_and_leaves() {
        let mut c = made(40);
        let touch = |c: &mut Cards, kind, x: i32, y: i32| {
            let part = |n: i32, of: u32| ((n as f32 + 0.5) / of as f32 * 65535.0) as u16;
            c.pointer(Pointer { kind, x: part(x, VIEW[0]), y: part(y, VIEW[1]) });
            c.present(4, VIEW, 1.0);
        };
        let l = c.layout();
        let first = c.tiles[c.shown[0]].place;
        let before = c.chosen[first];
        for kind in [POINTER_DOWN, POINTER_UP] {
            touch(&mut c, kind, l.left + 20, l.top + 20);
        }
        assert_ne!(c.chosen[first], before);
        touch(&mut c, POINTER_DOWN, 100, 500);
        touch(&mut c, POINTER_MOVE, 100, 380);
        touch(&mut c, POINTER_UP, 100, 380);
        assert!(c.scroll == 120 && c.chosen[first] != before);
        let done = c.hits.iter().find(|(_, t)| *t == Target::Button(DONE)).unwrap().0;
        touch(&mut c, POINTER_DOWN, done.x + 5, done.y + 5);
        touch(&mut c, POINTER_UP, done.x + 5, done.y + 5);
        /* nobody plays in a test: the choice cannot be stored, and that is said once */
        assert!(!c.closed && c.status.contains("could not be saved"));
        press(&mut c, pad::B);
        assert!(c.closed);
    }
    /// With a player's own game: `FGO_TEST_ROM=<App/rom>`, `FGO_TEST_SHOT=<file for the pixels>`, `FGO_TEST_VIEW=<w>x<h>`.
    #[test]
    fn a_real_screen() {
        let (Ok(shot), Some(archive)) = (std::env::var("FGO_TEST_SHOT"), card_box::read("rom/mst_data/arms_mst_trc.farc", 1 << 24)) else { return };
        let view = std::env::var("FGO_TEST_VIEW").ok().and_then(|v| v.split_once('x').map(|(w, h)| [w.parse().unwrap(), h.parse().unwrap()])).unwrap_or(VIEW);
        let prints = card_master::read_prints(&archive).unwrap();
        let cards: Vec<_> = [130u16, 8, 21, 12, 1282, 900, 1, 7, 50, 51]
            .into_iter()
            .chain((60..2400).step_by(63))
            .filter(|n| prints.contains_key(n))
            .map(|word0| Card { word0, word1: 0 })
            .collect();
        let mut c = Cards::new(&cards, &card_box::tray(&cards, None), &prints).unwrap();
        let start = std::time::Instant::now();
        let mut slowest = 0.0f32;
        let mut now = 0;
        while now < 100_000_000 || c.waiting > 0 {
            now += 16_000_000;
            let frame = std::time::Instant::now();
            c.present(now, view, view[1] as f32 / 720.0);
            slowest = slowest.max(frame.elapsed().as_secs_f32() * 1e3);
            std::thread::sleep(std::time::Duration::from_millis(5));
        }
        println!("{} in {:?}, slowest frame {slowest:.1} ms", c.describe(), start.elapsed());
        let frame = std::time::Instant::now();
        for _ in 0..20 {
            c.dirty = true;
            c.present(now, view, view[1] as f32 / 720.0);
        }
        println!("slowest: one drawing takes {:.1} ms", frame.elapsed().as_secs_f32() * 50.0);
        c.dirty = true;
        let layer = c.present(now, view, view[1] as f32 / 720.0).unwrap();
        // SAFETY: the layer's pixels are there until the next call.
        let pixels = unsafe { std::slice::from_raw_parts(layer.pixels, (layer.w * layer.h) as usize) };
        std::fs::write(shot, pixels.iter().flat_map(|p| p.to_le_bytes()).collect::<Vec<_>>()).unwrap();
    }
}
