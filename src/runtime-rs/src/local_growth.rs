//! What a Master has earned and spent: QP, points, materials, and how far each Servant was brought. The game computes all of it
//! itself and would only tell its server; here it is kept with the Master, as the game had it.
use crate::{
    Status,
    blob::{Blobs, Result, seal, unseal},
};
use std::{ffi::CStr, fmt::Write};

pub const KEY: &CStr = c"growth.local";
const MAGIC: &[u8; 4] = b"FGRW";
pub const BLOB_MAX: usize = 0x1_0000;
/// The kinds of materials that the game counts apart.
pub const BAGS: usize = 8;
const MOST_ITEMS: usize = 2000;
const MOST_SERVANTS: usize = 400;
const MOST_LIST: usize = 256;

/// The numbers of a Servant that are always there, in the order they are stored in.
pub const WORDS: usize = 22;
/// Names of the first numbers in the game's own text, by the length of their lists (0: a number of its own).
const NAMES: [(&str, usize); 14] = [
    ("lmt_cnt", 0),
    ("exp", 0),
    ("skl_lv", 3),
    ("skl_stp", 3),
    ("sprt_skl_lv", 3),
    ("sprt_skl_stp", 3),
    ("current_sprt_skl_idx", 0),
    ("max_np_lv", 0),
    ("enbl_ascnsn", 0),
    ("exceed_count", 0),
    ("bnd_exp", 0),
    ("np_stp", 0),
    ("bond_exceed_count", 0),
    ("is_enable_exceed", 0),
];

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Servant {
    pub id: u16,
    pub words: [i32; WORDS],
    /// The looks: of the Servant, and of their command cards.
    pub looks: [u16; 2],
    /// The card whose picture is shown, and those that were seen.
    pub picture: u16,
    pub pictures: Vec<u16>,
    pub costumes: Vec<(u16, i32)>,
    pub flavors: Vec<i32>,
    /// The talks that are open: 256 bits.
    pub talks: [u8; 32],
}
impl Servant {
    pub fn limit(&self) -> i32 {
        self.words[0]
    }
    pub fn experience(&self) -> i32 {
        self.words[1]
    }
    /// The text that the game reads a Servant of its server from.
    /// This Servant, with what a card of theirs says when that is more: their ascension, skills and grails.
    pub fn with_card(&self, card: &Self) -> Self {
        let mut s = self.clone();
        for i in [0, 2, 3, 4, 5, 6, 7, 17] {
            s.words[i] = s.words[i].max(card.words[i]);
        }
        s
    }
    pub fn json(&self) -> String {
        let mut o = format!("{{\"svt_id\":{}", self.id);
        let mut words = self.words.iter();
        for (name, length) in NAMES {
            let _ = match length {
                0 => write!(o, ",\"{name}\":{}", words.next().unwrap_or(&0)),
                n => write!(o, ",\"{name}\":{:?}", words.by_ref().take(n).collect::<Vec<_>>()),
            };
        }
        let [look, cards] = self.looks.map(|id| id as i16);
        let _ = write!(o, ",\"current_asset_sub_id\":{look},\"current_command_card_asset_sub_id\":{cards},\"costume_list\":[");
        for (i, (id, status)) in self.costumes.iter().enumerate() {
            let _ = write!(o, "{}{{\"asset_sub_id\":{},\"status\":{status}}}", if i > 0 { "," } else { "" }, *id as i16);
        }
        let _ = write!(o, "],\"current_saint_graph_tc_id\":{},\"saint_graph_tc_id_list\":{:?},\"unlocked_talk\":\"", self.picture as i16, self.pictures);
        /* the last bits first */
        for byte in self.talks.iter().rev() {
            let _ = write!(o, "{byte:02X}");
        }
        let _ = write!(o, "\",\"flavor_list\":{:?}}}", self.flavors);
        o
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Growth {
    pub qp: u32,
    pub friend_points: u32,
    pub prisms: u32,
    /// Number and amount, by number; none that the Master has 0 of.
    pub bags: [Vec<(i32, i32)>; BAGS],
    /// By number.
    pub servants: Vec<Servant>,
}
impl Growth {
    /// The Servants of `old` that are not here are added.
    pub fn with_absent(&mut self, old: &Self) {
        for s in &old.servants {
            if let Err(at) = self.servants.binary_search_by_key(&s.id, |n| n.id) {
                self.servants.insert(at, s.clone());
            }
        }
    }
    pub fn is_empty(&self) -> bool {
        *self == Self::default()
    }
    fn valid(&self) -> bool {
        self.bags.iter().map(Vec::len).sum::<usize>() <= MOST_ITEMS
            && self.bags.iter().all(|bag| bag.is_sorted_by(|a, b| a.0 < b.0) && bag.iter().all(|item| item.1 != 0))
            && self.servants.len() <= MOST_SERVANTS
            && self.servants.is_sorted_by(|a, b| a.id < b.id)
            && self.servants.iter().all(|s| s.pictures.len().max(s.costumes.len()).max(s.flavors.len()) <= MOST_LIST)
    }
    pub fn encode(&self) -> Result<Vec<u8>> {
        if !self.valid() {
            return Err(Status::Invalid);
        }
        let mut b = Vec::new();
        let count = |b: &mut Vec<u8>, n: usize| b.extend((n as u16).to_le_bytes());
        for n in [self.qp, self.friend_points, self.prisms] {
            b.extend(n.to_le_bytes());
        }
        for bag in &self.bags {
            count(&mut b, bag.len());
            bag.iter().for_each(|(id, amount)| b.extend([id.to_le_bytes(), amount.to_le_bytes()].concat()));
        }
        count(&mut b, self.servants.len());
        for s in &self.servants {
            b.extend(s.id.to_le_bytes());
            s.words.iter().for_each(|n| b.extend(n.to_le_bytes()));
            [s.looks[0], s.looks[1], s.picture].iter().for_each(|n| b.extend(n.to_le_bytes()));
            b.extend(s.talks);
            count(&mut b, s.pictures.len());
            s.pictures.iter().for_each(|n| b.extend(n.to_le_bytes()));
            count(&mut b, s.costumes.len());
            s.costumes.iter().for_each(|(id, status)| {
                b.extend(id.to_le_bytes());
                b.extend(status.to_le_bytes());
            });
            count(&mut b, s.flavors.len());
            s.flavors.iter().for_each(|n| b.extend(n.to_le_bytes()));
        }
        let b = seal(MAGIC, &b);
        if b.len() <= BLOB_MAX { Ok(b) } else { Err(Status::Invalid) }
    }
    pub fn decode(blob: &[u8]) -> Result<Self> {
        let read = || {
            let mut b = Bytes(unseal(blob, MAGIC)?);
            let mut g = Self { qp: b.word()? as u32, friend_points: b.word()? as u32, prisms: b.word()? as u32, ..Self::default() };
            for bag in &mut g.bags {
                *bag = b.list(|b| Some((b.word()?, b.word()?)))?;
            }
            g.servants = b.list(|b| {
                let mut s = Servant { id: b.half()?, ..Servant::default() };
                for n in &mut s.words {
                    *n = b.word()?;
                }
                s.looks = [b.half()?, b.half()?];
                s.picture = b.half()?;
                s.talks = b.take()?;
                s.pictures = b.list(Bytes::half)?;
                s.costumes = b.list(|b| Some((b.half()?, b.word()?)))?;
                s.flavors = b.list(Bytes::word)?;
                Some(s)
            })?;
            (b.0.is_empty() && g.valid()).then_some(g)
        };
        read().ok_or(Status::Invalid)
    }
    /// Everything that `old` counts is known here, though it may have been spent. A player's record that was emptied, or is
    /// another player's, does not follow the old one.
    pub fn follows(&self, old: &Self, known: impl Fn(usize, i32) -> bool) -> bool {
        let bags = old.bags.iter().enumerate().all(|(bag, items)| items.iter().all(|item| known(bag, item.0)));
        bags && old.servants.iter().all(|s| {
            let now = self.servants.binary_search_by_key(&s.id, |n| n.id).map(|i| &self.servants[i]);
            now.is_ok_and(|n| n.experience() >= s.experience() && n.limit() >= s.limit())
        })
    }
}
/// What is left to read of a record.
struct Bytes<'a>(&'a [u8]);
impl Bytes<'_> {
    fn take<const N: usize>(&mut self) -> Option<[u8; N]> {
        let (first, rest) = self.0.split_first_chunk()?;
        self.0 = rest;
        Some(*first)
    }
    fn half(&mut self) -> Option<u16> {
        self.take().map(u16::from_le_bytes)
    }
    fn word(&mut self) -> Option<i32> {
        self.take().map(i32::from_le_bytes)
    }
    fn list<T>(&mut self, read: impl Fn(&mut Self) -> Option<T>) -> Option<Vec<T>> {
        let count = self.half()?;
        (0..count).map(|_| read(self)).collect()
    }
}

/// Never written = nothing earned yet.
pub fn load(store: &dyn Blobs) -> Result<Growth> {
    match store.read(KEY, BLOB_MAX) {
        Ok(blob) => Growth::decode(&blob),
        Err(Status::Unavailable) => Ok(Growth::default()),
        Err(e) => Err(e),
    }
}
pub fn put(store: &dyn Blobs, growth: &Growth) -> Result<()> {
    store.write(KEY, &growth.encode()?)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn some() -> Growth {
        let mut g = Growth { qp: 1_001_000, friend_points: 3, prisms: 5, ..Growth::default() };
        g.bags[0] = vec![(1, 10), (7, 2)];
        g.bags[7] = vec![(3, 1)];
        let mut s =
            Servant { id: 11, looks: [0, 0xffff], picture: 130, pictures: vec![130, 131], costumes: vec![(2, 1)], flavors: vec![4], ..Servant::default() };
        s.words = std::array::from_fn(|i| i as i32 - 1);
        s.talks[0] = 1;
        s.talks[31] = 0x80;
        g.servants = vec![s, Servant { id: 12, ..Servant::default() }];
        g
    }
    #[test]
    fn kept_as_it_was() {
        let g = some();
        let blob = g.encode().unwrap();
        assert_eq!(Growth::decode(&blob), Ok(g));
        for cut in 0..blob.len() {
            assert!(Growth::decode(&blob[..cut]).is_err());
        }
        for at in 0..blob.len() {
            let mut bad = blob.clone();
            bad[at] ^= 0x10;
            assert!(Growth::decode(&bad).is_err());
        }
    }
    #[test]
    fn a_full_box_fits() {
        let mut g = some();
        let s = Servant { pictures: vec![1; 5], costumes: vec![(1, 0); 3], flavors: vec![1; 10], ..Servant::default() };
        g.servants = (1..=250).map(|id| Servant { id, ..s.clone() }).collect();
        g.bags = std::array::from_fn(|_| (1..=120).map(|id| (id, 9)).collect());
        assert!(g.encode().is_ok());
        g.servants.swap(0, 1);
        assert_eq!(g.encode(), Err(Status::Invalid));
    }
    #[test]
    fn absent_servants_stay() {
        let old = some();
        let mut now = old.clone();
        now.servants.remove(0);
        now.with_absent(&old);
        assert_eq!(now, old);
        let card = Servant { id: 11, words: std::array::from_fn(|i| if i == 0 { 2 } else { 1 }), ..Servant::default() };
        let s = old.servants[0].with_card(&card);
        assert_eq!((s.words[0], &s.words[2..8]), (2, &[1, 2, 3, 4, 5, 6][..]));
        assert_eq!((s.words[1], s.words[18]), (old.servants[0].words[1], old.servants[0].words[18]));
    }
    #[test]
    fn only_the_same_player_goes_on() {
        let old = some();
        let known = |_: usize, _: i32| true;
        let mut now = old.clone();
        now.qp = 0;
        now.bags[0].clear();
        now.servants[0].words[1] += 100;
        assert!(now.follows(&old, known));
        assert!(!now.follows(&old, |bag, id| (bag, id) != (0, 7)));
        now.servants[0].words[1] = -5;
        assert!(!now.follows(&old, known));
        assert!(!Growth::default().follows(&old, known));
        assert!(old.follows(&Growth::default(), known));
    }
    #[test]
    fn the_games_text() {
        let text = some().servants[0].json();
        assert!(text.starts_with("{\"svt_id\":11,\"lmt_cnt\":-1,\"exp\":0,\"skl_lv\":[1, 2, 3],\"skl_stp\":[4, 5, 6],"));
        assert!(text.contains("\"is_enable_exceed\":20,\"current_asset_sub_id\":0,\"current_command_card_asset_sub_id\":-1,"));
        assert!(text.contains(&format!("\"unlocked_talk\":\"80{}01\"", "0".repeat(60))));
    }
}
