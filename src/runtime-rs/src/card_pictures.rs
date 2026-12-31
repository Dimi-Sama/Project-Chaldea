//! The pictures of the cards, from the player's own game: `rom/sprite/spr_trc_*.farc` and the list of sprites beside it. They
//! lie on their side in the textures, upside down, in BC7. Nothing of them is kept.
use crate::card_master::{self, Print};

/// What a file of pictures holds at most.
pub const MOST_BYTES: usize = card_master::MOST_BYTES;

/// Opaque or premultiplied RGBA8, upright.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Image {
    pub w: usize,
    pub h: usize,
    pub px: Vec<u32>,
}

fn stem(print: &Print) -> String {
    format!("{}_{:05}", if print.kind == 1 { "svt" } else { "craft" }, print.id)
}
/// The list of sprites, and the archive.
pub fn paths(print: &Print) -> [String; 2] {
    let stem = stem(print);
    [format!("rom/sprite/spr_trc_{stem}_table.bin"), format!("rom/sprite/spr_trc_{stem}.farc")]
}

fn word(data: &[u8], at: usize) -> Option<usize> {
    Some(u32::from_le_bytes(data.get(at..at.checked_add(4)?)?.try_into().ok()?) as usize)
}
/// Where a sprite is: the texture, its size, and the edges left, top (from below), right, bottom.
#[derive(Debug, PartialEq, Eq)]
struct Place {
    texture: usize,
    size: [usize; 2],
    edges: [usize; 4],
}
fn place(table: &[u8], sprite: &str) -> Option<Place> {
    let mut at = 8;
    let text = |at: &mut usize| {
        let from = *at + 4;
        let end = from.checked_add(word(table, *at)?)?;
        *at = end;
        table.get(from..end)
    };
    /* the merged textures come first in the archive, and the others are counted apart */
    let mut merged = 0;
    let mut found = None;
    for _ in 0..word(table, 4)? {
        at += 4;
        let (texture, name) = (text(&mut at)?, text(&mut at)?);
        let n = |i: usize| word(table, at + 4 * i);
        /* the texture's number ends its name */
        let texture = std::str::from_utf8(texture).ok()?;
        let number: usize = texture.rsplit('_').next()?.parse().ok()?;
        let alone = texture.contains("_nomerge_");
        if !alone {
            merged = merged.max(number.checked_add(1)?);
        }
        if name.ends_with(sprite.as_bytes()) {
            found = Some((alone, Place { texture: number, size: [n(0)?, n(1)?], edges: [n(4)?, n(3)?, n(2)?, n(5)?] }));
        }
        at += 24;
    }
    let (alone, place) = found?;
    Some(Place { texture: place.texture.checked_add(if alone { merged } else { 0 })?, ..place })
}
/// The card out of its unpacked textures.
fn cut(textures: &[u8], place: &Place) -> Option<Image> {
    const BC7: usize = 130;
    if !textures.starts_with(b"TXP\x03") || place.texture >= word(textures, 4)? {
        return None;
    }
    let head = word(textures, 12usize.checked_add(place.texture.checked_mul(4)?)?)?.checked_add(0x10)?;
    let [w, h] = place.size;
    let [x0, y0, x1, y1] = place.edges;
    let fits = x0 < x1 && x1 <= w && y0 < y1 && y1 <= h && w <= 4096 && h <= 4096;
    if !fits || [word(textures, head + 4)?, word(textures, head + 8)?, word(textures, head + 12)?] != [w, h, BC7] {
        return None;
    }
    let (across, down) = (w.div_ceil(4), h.div_ceil(4));
    let blocks = textures.get(head + 0x18..)?.get(..across * down * 16)?;
    /* the rows from below, then a quarter turn */
    let (width, height) = (y1 - y0, x1 - x0);
    let mut px = vec![0; width * height];
    let mut block = [0u8; 64];
    for by in (h - y1) / 4..(h - y0).div_ceil(4) {
        for bx in x0 / 4..x1.div_ceil(4) {
            let from = (by * across + bx) * 16;
            bcdec_rs::bc7(&blocks[from..from + 16], &mut block, 16);
            for (i, rgba) in block.as_chunks::<4>().0.iter().enumerate() {
                let (x, y) = (bx * 4 + i % 4, by * 4 + i / 4);
                if (x0..x1).contains(&x) && (h - y1..h - y0).contains(&y) {
                    let c = [0, 1, 2, 3].map(|k| u32::from(rgba[k]));
                    px[(x1 - 1 - x) * width + (h - 1 - y - y0)] = crate::ui_canvas::rgba(c[0], c[1], c[2], c[3]);
                }
            }
        }
    }
    Some(Image { w: width, h: height, px })
}
/// The picture of `print`, no larger than it is needed; `table` and `archive` are the files of `paths`.
pub fn decode(print: &Print, table: &[u8], archive: &[u8], large: bool) -> Option<Image> {
    let sprite = format!("_trc_{}_{:02}{}", stem(print), print.limit, if large { "_big" } else { "" });
    let place = place(table, &sprite).or_else(|| place(table, &format!("_trc_{}_00{}", stem(print), if large { "_big" } else { "" })))?;
    cut(&card_master::unpack(archive, b"texture.bin")?, &place)
}

/// For each new pixel of a line: the first old one under it, and the share of each.
fn shares(from: usize, to: usize) -> Vec<(usize, Vec<f32>)> {
    let step = from as f32 / to as f32;
    let half = step.max(1.0) * 0.5;
    let share = |i: usize| {
        let centre = (i as f32 + 0.5) * step;
        let (low, high) = ((centre - half).max(0.0), (centre + half).min(from as f32));
        let first = (low as usize).min(from - 1);
        let covered = |p: usize| (high.min((p + 1) as f32) - low.max(p as f32)).max(0.0);
        let last = (high.ceil() as usize).clamp(first + 1, from);
        let all: Vec<f32> = (first..last).map(covered).collect();
        let sum: f32 = all.iter().sum();
        (first, if sum > 0.0 { all.iter().map(|s| s / sum).collect() } else { vec![1.0] })
    };
    (0..to).map(share).collect()
}
impl Image {
    /// This picture in another size: the mean of what each pixel covers.
    pub fn scaled(&self, w: usize, h: usize) -> Self {
        if w == 0 || h == 0 || self.w == 0 || self.h == 0 {
            return Self::default();
        }
        let mean =
            |pixels: &mut dyn Iterator<Item = ([f32; 4], f32)>| pixels.fold([0.0f32; 4], |sum, (c, share)| std::array::from_fn(|k| sum[k] + c[k] * share));
        let columns = shares(self.w, w);
        let lines: Vec<[f32; 4]> = self
            .px
            .chunks_exact(self.w)
            .flat_map(|line| {
                columns.iter().map(move |(first, share)| mean(&mut line[*first..].iter().map(|p| p.to_le_bytes().map(f32::from)).zip(share.iter().copied())))
            })
            .collect();
        let px = shares(self.h, h).into_iter().flat_map(|(first, share)| {
            let lines = &lines;
            let pixel = move |x| {
                let c = mean(&mut share.iter().enumerate().map(|(i, &s)| (lines[(first + i) * w + x], s)));
                u32::from_le_bytes(c.map(|v| (v + 0.5) as u8))
            };
            (0..w).map(pixel).collect::<Vec<_>>()
        });
        Self { w, h, px: px.collect() }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn table(entries: &[(&str, &str, [u32; 6])]) -> Vec<u8> {
        let mut t = [&[0x16, 1, 9, 0x14][..], &(entries.len() as u32).to_le_bytes()].concat();
        for (i, (texture, name, numbers)) in (0u32..).zip(entries) {
            t.extend(i.to_le_bytes());
            for text in [texture, name] {
                t.extend((text.len() as u32).to_le_bytes());
                t.extend(text.bytes());
            }
            t.extend(numbers.iter().flat_map(|n| n.to_le_bytes()));
        }
        t
    }
    /// A block of one grey (BC7 mode 5: 7 bits a channel, no turn, opaque).
    fn block(grey: u8) -> [u8; 16] {
        let g = u128::from(grey >> 1);
        let color = (0..6).fold(0u128, |all, i| all | g << (7 * i));
        (1u128 << 5 | color << 8 | 0xffffu128 << 50).to_le_bytes()
    }
    fn textures(w: u32, h: u32, blocks: &[[u8; 16]]) -> Vec<u8> {
        let head = [0u32, 1, 0, 16].map(u32::to_le_bytes).concat();
        let mut t = head;
        t[..4].copy_from_slice(b"TXP\x03");
        t.extend([0; 16]);
        t.extend([0, w, h, 130, 0, 0].map(u32::to_le_bytes).concat());
        t.extend(blocks.concat());
        t
    }
    fn print() -> Print {
        Print { number: 1, kind: 1, id: 11, limit: 1, ..Print::default() }
    }

    #[test]
    fn a_sprite_is_found_and_turned() {
        let edges = [8, 0, 0, 8];
        let t = table(&[
            ("svt_nomerge_bc7_000", "A_trc_svt_00011_00", [8, 8, 1, 1, 1, 1]),
            ("svt_nomerge_bc7_000", "A_trc_svt_00011_01", [8, 8, edges[0], edges[1], edges[2], edges[3]]),
        ]);
        let place = place(&t, "_trc_svt_00011_01").unwrap();
        assert_eq!(place, Place { texture: 0, size: [8, 8], edges: [0, 0, 8, 8] });
        let mixed = table(&[("svt_merge_bc7_002", "A_00", [0; 6]), ("svt_nomerge_bc7_001", "A_01", [0; 6])]);
        assert_eq!(["_00", "_01"].map(|s| super::place(&mixed, s).unwrap().texture), [2, 4]);
        /* stored: top left, top right, bottom left, bottom right */
        let stored = textures(8, 8, &[10, 20, 30, 40].map(block));
        let image = cut(&stored, &place).unwrap();
        let grey = |x: usize, y: usize| image.px[y * image.w + x] & 0xff;
        assert_eq!((image.w, image.h), (8, 8));
        /* the right edge is up, and the bottom row left */
        assert_eq!([grey(0, 0), grey(7, 0), grey(0, 7), grey(7, 7)], [40, 20, 30, 10]);
        for end in 0..stored.len() {
            assert!(cut(&stored[..end], &place).is_none());
        }
        for end in 0..t.len() - 24 {
            _ = super::place(&t[..end], "_01");
        }
    }
    #[test]
    fn sizes() {
        let image = Image { w: 2, h: 2, px: vec![0xff00_0000, 0xff00_0064, 0xff00_0064, 0xff00_00c8] };
        assert_eq!(image.scaled(1, 1).px, [0xff00_0064]);
        assert_eq!(image.scaled(2, 2), image);
        let large = image.scaled(5, 7);
        assert_eq!((large.px.len(), large.px[0], large.px[34]), (35, 0xff00_0000, 0xff00_00c8));
        assert_eq!(image.scaled(0, 3), Image::default());
    }
    /// With a player's own game: `FGO_TEST_ROM=<App/rom>`; every card has both of its pictures.
    #[test]
    fn real_pictures() {
        let Ok(rom) = std::env::var("FGO_TEST_ROM") else { return };
        let prints = card_master::read_prints(&std::fs::read(format!("{rom}/mst_data/arms_mst_trc.farc")).unwrap()).unwrap();
        let every = std::env::var("FGO_TEST_EVERY").ok().and_then(|n| n.parse().ok()).unwrap_or(40);
        let mut bad = Vec::new();
        for print in prints.values().step_by(every) {
            let [table, archive] = paths(print).map(|p| std::fs::read(p.replacen("rom", &rom, 1)).unwrap());
            for (large, size) in [(false, (146, 230)), (true, (640, 1014))] {
                let image = decode(print, &table, &archive, large).map(|i| (i.w, i.h));
                bad.extend((image != Some(size)).then(|| (print.clone(), large)));
            }
        }
        assert!(bad.is_empty(), "{} without a picture: {:?}", bad.len(), &bad[..bad.len().min(6)]);
    }
    #[test]
    fn names_of_the_files() {
        assert_eq!(paths(&print())[1], "rom/sprite/spr_trc_svt_00011.farc");
        assert_eq!(paths(&Print { kind: 2, id: 700, ..print() })[0], "rom/sprite/spr_trc_craft_00700_table.bin");
    }
}
