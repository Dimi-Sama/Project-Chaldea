//! The card draw of a sortie, stored before it is shown so that a restart never rerolls and never grants twice
//! (contract: `src/runtime/local_sortie.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get16, get32, seal, unseal},
    local_master::{Card, MAX_CARDS as MASTER_CARDS, Master},
    local_summon::{draw as draw_cards, mix, pool, servant, valid as pool_card},
};
use std::ffi::CStr;

pub const KEY: &CStr = c"sortie.local";
pub const MAX_CARDS: usize = 10;
const MAGIC: &[u8; 4] = b"FSRT";
const HEAD: usize = 4 + 4 + 1 + 4 + 4 + 2 + 1;
const BLOB_MAX: usize = 8 + HEAD + 4 * MAX_CARDS + 4;

/// `fgo_local_sortie`.
#[repr(C)]
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Sortie {
    pub profile_id: u32,
    /// Committed draws so far.
    pub sequence: u32,
    pub pending: u8,
    pub zero: [u8; 3],
    pub quest_id: u32,
    pub lineup_id: u32,
    /// The Master's card count when the pending draw was made.
    pub base_count: u16,
    pub count: u8,
    pub zero_count: u8,
    pub cards: [Card; MAX_CARDS],
}
/// `fgo_sortie_outcome`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Drawn = 0,
    Resumed = 1,
    Granted = 2,
    Already = 3,
    Refused = 4,
}

impl Sortie {
    fn cards(&self) -> &[Card] {
        &self.cards[..usize::from(self.count).min(MAX_CARDS)]
    }
    pub fn valid(&self) -> bool {
        match self.pending {
            0 => self.count == 0 && self.base_count == 0 && self.quest_id == 0 && self.lineup_id == 0,
            1 => (1..=MAX_CARDS).contains(&self.count.into()) && usize::from(self.base_count) <= MASTER_CARDS && self.cards().iter().all(|&c| pool_card(c)),
            _ => false,
        }
    }
    pub fn encode(&self) -> Result<Vec<u8>> {
        if !self.valid() {
            return Err(Status::Invalid);
        }
        let mut b = Vec::with_capacity(BLOB_MAX);
        b.extend(self.profile_id.to_le_bytes());
        b.extend(self.sequence.to_le_bytes());
        b.push(self.pending);
        b.extend(self.quest_id.to_le_bytes());
        b.extend(self.lineup_id.to_le_bytes());
        b.extend(self.base_count.to_le_bytes());
        b.push(self.count);
        b.extend(self.cards().iter().flat_map(|c| c.bytes()));
        Ok(seal(MAGIC, &b))
    }
    pub fn decode(blob: &[u8]) -> Result<Self> {
        let read = || {
            let (head, cards) = unseal(blob, MAGIC)?.split_at_checked(HEAD)?;
            let mut r = Self {
                profile_id: get32(head, 0),
                sequence: get32(head, 4),
                pending: head[8],
                quest_id: get32(head, 9),
                lineup_id: get32(head, 13),
                base_count: get16(head, 17),
                count: head[19],
                ..Self::default()
            };
            if usize::from(r.count) > MAX_CARDS || cards.len() != 4 * usize::from(r.count) {
                return None;
            }
            for (to, from) in r.cards.iter_mut().zip(cards.as_chunks::<4>().0) {
                *to = Card::read(from);
            }
            r.valid().then_some(r)
        };
        read().ok_or(Status::Invalid)
    }
    /// Never written = nothing drawn yet. Another profile's draws are refused.
    pub fn load(store: &dyn Blobs, profile_id: u32) -> Result<Self> {
        match store.read(KEY, BLOB_MAX + 1) {
            Ok(blob) => Self::decode(&blob).and_then(|r| if r.profile_id == profile_id { Ok(r) } else { Err(Status::Invalid) }),
            Err(Status::Unavailable) => Ok(Self { profile_id, ..Self::default() }),
            Err(e) => Err(e),
        }
    }
    fn save(&self, store: &dyn Blobs) -> Result<()> {
        store.write(KEY, &self.encode()?)
    }
    /// The record after this draw was granted.
    fn cleared(&self) -> Self {
        Self { profile_id: self.profile_id, sequence: self.sequence.wrapping_add(1), ..Self::default() }
    }
    /// The Master holds exactly this draw on top of the cards it had: only the clearing was interrupted.
    fn granted_to(&self, m: &Master) -> bool {
        m.cards().get(self.base_count.into()..).is_some_and(|new| new == self.cards())
    }
}

/// `count` different pool cards for one draw of one profile, always the same ones.
pub fn draw(profile_id: u32, sequence: u32, count: usize) -> Result<Vec<Card>> {
    if !(1..=MAX_CARDS).contains(&count) || pool().is_empty() {
        return Err(Status::Invalid);
    }
    let stream = mix(profile_id ^ 0x5d1e_5eed) ^ sequence.wrapping_mul(0x9e37_79b9);
    Ok(draw_cards(count, |i| mix(stream ^ i.wrapping_mul(0x85eb_ca6b))))
}

pub fn begin(store: &dyn Blobs, profile_id: u32, quest_id: u32, lineup_id: u32, count: usize) -> Result<(Vec<Card>, Outcome)> {
    if !(1..=MAX_CARDS).contains(&count) {
        return Err(Status::Invalid);
    }
    let master = Master::load_registered(store)?;
    let mut r = Sortie::load(store, profile_id)?;
    if r.pending != 0 && r.granted_to(&master) {
        r = r.cleared();
        r.save(store)?;
    }
    let room = usize::from(master.card_count) + count <= MASTER_CARDS;
    if r.pending != 0 {
        if r.cards().len() != count {
            return Err(Status::Invalid);
        }
        if master.card_count != r.base_count {
            /* The Master changed in another way (a restored backup): the same cards stay pending on top of what it has now. */
            if !room {
                return Err(Status::Invalid);
            }
            r.base_count = master.card_count;
            r.save(store)?;
        }
        return Ok((r.cards().to_vec(), Outcome::Resumed));
    }
    if !room {
        return Err(Status::Invalid);
    }
    let cards = draw(profile_id, r.sequence, count)?;
    r.cards[..count].copy_from_slice(&cards);
    (r.pending, r.count, r.base_count, r.quest_id, r.lineup_id) = (1, count as u8, master.card_count, quest_id, lineup_id);
    r.save(store)?;
    Ok((cards, Outcome::Drawn))
}

/// The second value is right also when the last write failed: the cards are granted then, and the next commit only clears.
pub fn commit(store: &dyn Blobs, profile_id: u32, cards: &[Card]) -> (Result<()>, Outcome) {
    let grant = || {
        if !(1..=MAX_CARDS).contains(&cards.len()) {
            return Err(Status::Invalid);
        }
        let mut master = Master::load_registered(store)?;
        let r = Sortie::load(store, profile_id)?;
        if r.pending == 0 || r.cards() != cards {
            return Err(Status::Invalid);
        }
        if master.card_count == r.base_count {
            master.add_cards(cards)?;
            master.save(store)?; /* on failure nothing is granted and the draw stays pending */
            Ok((r, Outcome::Granted))
        } else if r.granted_to(&master) {
            Ok((r, Outcome::Already))
        } else {
            Err(Status::Invalid)
        }
    };
    match grant() {
        Ok((r, outcome)) => (r.cleared().save(store), outcome),
        Err(e) => (Err(e), Outcome::Refused),
    }
}

/// The Master has no copy of this card, and no card of this Servant.
pub fn novelty(m: &Master, card: Card) -> (bool, bool) {
    let new_id = m.cards().iter().all(|c| c.word0 != card.word0);
    let new_servant = servant(card.word0).filter(|&s| s != 0).is_some_and(|s| m.cards().iter().all(|c| servant(c.word0) != Some(s)));
    (new_id, new_servant)
}

mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, give};
    use std::{ffi::c_int, ptr::copy_nonoverlapping, slice};

    /// # Safety
    /// `r` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_sortie_valid(r: *const Sortie) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.is_some_and(Sortie::valid).into()
    }
    /// # Safety
    /// `r` is null or readable, `out` null or writable for `capacity` bytes, `bytes` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_sortie_encode(r: *const Sortie, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match r.as_ref() {
                Some(r) if !out.is_null() && !bytes.is_null() => r.encode().and_then(|b| give(&b, out, capacity, bytes)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `blob` is null or readable for `bytes`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_sortie_decode(blob: *const u8, bytes: u64, out: *mut Sortie) -> Status {
        if blob.is_null() || out.is_null() || bytes > BLOB_MAX as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { Sortie::decode(slice::from_raw_parts(blob, bytes as usize)).map(|r| out.write(r)).into() }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_sortie_load(s: *const ArcadeStorage, profile_id: u32, out: *mut Sortie) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if !out.is_null() => Sortie::load(s, profile_id).map(|r| out.write(r)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `out` is null or writable for `count` cards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sortie_draw(profile_id: u32, sequence: u32, count: u32, out: *mut Card) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise; there are `count` cards.
        draw(profile_id, sequence, count as usize).map(|c| unsafe { copy_nonoverlapping(c.as_ptr(), out, c.len()) }).into()
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` null or writable for `count` cards, `outcome` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sortie_begin(s: *const ArcadeStorage, profile_id: u32, quest_id: u32, lineup_id: u32, count: u32, out: *mut Card, outcome: *mut Outcome) -> Status {
        // SAFETY: the caller's promise; there are `count` cards.
        unsafe {
            let result = match s.as_ref() {
                Some(s) if s.read.is_some() && s.write.is_some() && !out.is_null() => begin(s, profile_id, quest_id, lineup_id, count as usize),
                _ => Err(Status::Invalid),
            };
            if !outcome.is_null() {
                outcome.write(result.as_ref().map_or(Outcome::Refused, |r| r.1));
            }
            result.map(|(cards, _)| copy_nonoverlapping(cards.as_ptr(), out, cards.len())).into()
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `cards` null or readable for `count` cards, `outcome` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sortie_commit(s: *const ArcadeStorage, profile_id: u32, cards: *const Card, count: u32, outcome: *mut Outcome) -> Status {
        // SAFETY: the caller's promise; no more than a draw is looked at.
        unsafe {
            let (result, what) = match s.as_ref() {
                Some(s) if s.read.is_some() && s.write.is_some() && !cards.is_null() && count as usize <= MAX_CARDS => {
                    commit(s, profile_id, slice::from_raw_parts(cards, count as usize))
                }
                _ => (Err(Status::Invalid), Outcome::Refused),
            };
            if !outcome.is_null() {
                outcome.write(what);
            }
            result.into()
        }
    }
    /// # Safety
    /// `m` and `card` are null or readable, the results null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sortie_novelty(m: *const Master, card: *const Card, is_new: *mut c_int, is_new_unique: *mut c_int) {
        // SAFETY: the caller's promise.
        unsafe {
            let empty = Master::default();
            let (id, unique) = card.as_ref().map_or((false, false), |&c| novelty(m.as_ref().unwrap_or(&empty), c));
            for (to, value) in [(is_new, id), (is_new_unique, unique)] {
                if !to.is_null() {
                    to.write(value.into());
                }
            }
        }
    }
}
