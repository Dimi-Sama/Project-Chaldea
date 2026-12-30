//! Where the game can be touched now. The game's touch screen task keeps a list of touch areas, and most of the menus put
//! their buttons in the table of a "touch report" area, each with its corners and its name. It is only read, never changed.
//! All sizes are of the game's screen of 1920x1080.

/// The touch screen's manager (null while there is none).
const MANAGER: u64 = 0x1_41f1_1ee8;
const REPORT: u64 = 0x1_414e_a940;
const BUTTON: u64 = 0x1_4132_a690;
/// The size of the coordinates that areas are given in, when it is that of the game's screen.
const FULL: u32 = 16;
pub const SCREEN: [f32; 2] = [1920.0, 1080.0];

#[derive(Clone, Debug, PartialEq)]
pub struct Place {
    /// Left, top, right, bottom.
    pub corners: [f32; 4],
    /// The game asks the higher ones first.
    pub layer: u32,
    pub kind: Kind,
    /// The number of its area; the areas are asked in the order of this list.
    pub area: u64,
    pub id: u32,
    pub name: String,
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    /// A whole area of an unknown class.
    Area,
    /// A button that is an area of its own.
    Button,
    /// An area that looks at the finger itself; its named buttons follow.
    Report,
    /// A button of the report before it.
    Named,
    /// A window of the game's `dw` library.
    Widget,
}

type Read<'a> = &'a dyn Fn(u64, &mut [u8]) -> bool;
/// What reads the game's memory: at most 16 bytes, false when it is not there. The second one is for the buttons of a report,
/// of which there are a thousand: it needs not look whether they are there.
pub struct Reader<'a>(pub Read<'a>, pub Read<'a>);
impl Reader<'_> {
    fn bytes<const N: usize>(&self, at: u64) -> Option<[u8; N]> {
        let mut b = [0; N];
        (at >= 0x10000 && (self.0)(at, &mut b)).then_some(b)
    }
    fn u32(&self, at: u64) -> Option<u32> {
        self.bytes(at).map(u32::from_le_bytes)
    }
    fn u64(&self, at: u64) -> Option<u64> {
        self.bytes(at).map(u64::from_le_bytes)
    }
    fn byte(&self, at: u64) -> Option<u8> {
        self.bytes(at).map(|[b]| b)
    }
    fn four(&self, at: u64) -> Option<[f32; 4]> {
        let b: [u8; 16] = self.bytes(at)?;
        Some(std::array::from_fn(|i| f32::from_le_bytes([b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]])))
    }
    /// The name of a button; the C++ library keeps up to fifteen letters in place.
    fn name(&self, at: u64) -> Option<String> {
        let (size, room) = (self.u64(at + 16)?, self.u64(at + 24)?);
        let from = if room >= 16 { self.u64(at)? } else { at };
        let mut text = vec![0; size.min(48) as usize];
        for (i, part) in text.chunks_mut(16).enumerate() {
            if !(self.0)(from + 16 * i as u64, part) {
                return None;
            }
        }
        Some(String::from_utf8_lossy(&text).into_owned())
    }

    /// Every place, the ones that are asked first at the front. Empty when the game's lists are not as expected.
    pub fn all(&self) -> Vec<Place> {
        self.walk().unwrap_or_default()
    }
    fn walk(&self) -> Option<Vec<Place>> {
        let manager = self.u64(MANAGER)?;
        let (mut out, head) = (Vec::new(), self.u64(manager)?);
        let mut node = self.u64(head)?;
        for _ in 0..256 {
            if node == head {
                break;
            }
            let area = self.u64(node + 16)?;
            self.area(area, &mut out);
            node = self.u64(node)?;
        }
        if self.u32(manager + 0xe0)? & 1 == 0 {
            for layer in 0..8 {
                let mut at = self.u64(manager + 0x20 + 24 * u64::from(layer))?;
                for _ in 0..256 {
                    if at == 0 {
                        break;
                    }
                    if self.byte(at + 0x20)? & 2 != 0 {
                        let [x, y, w, h] = self.four(at + 0x10)?;
                        out.push(Place { corners: [x, y, x + w, y + h], layer, kind: Kind::Widget, area: at, id: 0, name: String::new() });
                    }
                    at = self.u64(at)?;
                }
            }
        }
        /* the same order as the game's: by layer, and in the list's order in each; its widgets come first */
        out.sort_by_key(|p| (std::cmp::Reverse(p.layer), p.kind != Kind::Widget));
        Some(out)
    }
    fn area(&self, area: u64, out: &mut Vec<Place>) -> Option<()> {
        if self.byte(area + 0x34)? == 0 || self.u32(area + 0x24)? != FULL {
            return None;
        }
        let (table, layer, id) = (self.u64(area)?, self.u32(area + 12)?, self.u32(area + 8)?);
        let [x, y, radius, right] = self.four(area + 16)?;
        let bottom = f32::from_bits(self.u32(area + 32)?);
        let corners = if radius > 0.0 { [x - radius, y - radius, x + radius, y + radius] } else { [x, y, right, bottom] };
        let kind = match table {
            REPORT => Kind::Report,
            BUTTON => Kind::Button,
            _ => Kind::Area,
        };
        out.push(Place { corners, layer, kind, area, id, name: String::new() });
        if kind != Kind::Report {
            return Some(());
        }
        /* the table of its buttons is a std::map: its nodes hold left, parent, right, colour, "no node", then the button */
        let root = self.u64(self.u64(area + 0x90)? + 8)?;
        let quick = Reader(self.1, self.1);
        let mut waiting = vec![root];
        let mut left = 16384;
        while let Some(node) = waiting.pop() {
            left -= 1;
            if left == 0 || quick.byte(node + 0x19)? != 0 {
                continue;
            }
            waiting.extend([quick.u64(node)?, quick.u64(node + 16)?]);
            /* the game keeps those that it took away, with nothing in them */
            let corners = quick.four(node + 0x60)?;
            if corners[0] >= corners[2] || corners[1] >= corners[3] {
                continue;
            }
            let name = quick.name(node + 0x40)?;
            out.push(Place { corners, layer, kind: Kind::Named, area, id: quick.u32(node + 0x20)?, name });
        }
        Some(())
    }
}
