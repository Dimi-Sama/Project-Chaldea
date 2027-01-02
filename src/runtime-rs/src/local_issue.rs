//! The ledger of cards issued digitally, next to the Master that owns them (contract: `src/runtime/local_issue.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get16, seal, unseal},
    local_master::{Card, MAX_CARDS, Master},
    local_summon::fits,
};
use std::ffi::CStr;

pub const KEY: &CStr = c"issue.local";
const MAGIC: &[u8; 4] = b"FISS";
const BLOB_MAX: usize = 4 + 4 + 2 + 4 * MAX_CARDS + 4;

/// `fgo_local_issue`: the cards in the order they were issued.
#[repr(C)]
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Ledger {
    pub count: u16,
    pub cards: [Card; MAX_CARDS],
}
impl Default for Ledger {
    fn default() -> Self {
        Self { count: 0, cards: [Card::default(); MAX_CARDS] }
    }
}

/// `fgo_issue_outcome`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Recorded = 0,
    Already = 1,
    NotOwned = 2,
    NoMaster = 3,
    Refused = 4,
}

impl Ledger {
    pub fn cards(&self) -> &[Card] {
        &self.cards[..usize::from(self.count).min(MAX_CARDS)]
    }
    pub fn issued(&self, card: Card) -> usize {
        self.cards().iter().filter(|&&c| c == card).count()
    }
    pub fn valid(&self) -> bool {
        usize::from(self.count) <= MAX_CARDS && self.cards().iter().all(|&c| fits(c))
    }
    /// No card was issued more often than the Master owns it.
    pub fn belongs_to(&self, m: &Master) -> bool {
        self.cards().iter().all(|&c| self.issued(c) <= m.owned(c))
    }
    pub fn encode(&self) -> Result<Vec<u8>> {
        if !self.valid() {
            return Err(Status::Invalid);
        }
        let mut b = self.count.to_le_bytes().to_vec();
        b.extend(self.cards().iter().flat_map(|c| c.bytes()));
        Ok(seal(MAGIC, &b))
    }
    pub fn decode(blob: &[u8]) -> Result<Self> {
        let read = || {
            let b = unseal(blob, MAGIC).filter(|b| b.len() >= 2)?;
            let mut l = Self { count: get16(b, 0), ..Self::default() };
            if usize::from(l.count) > MAX_CARDS || b.len() != 2 + 4 * usize::from(l.count) {
                return None;
            }
            for (to, from) in l.cards.iter_mut().zip(b[2..].as_chunks::<4>().0) {
                *to = Card::read(from);
            }
            l.valid().then_some(l)
        };
        read().ok_or(Status::Invalid)
    }
    /// Never written = nothing issued yet.
    pub fn load(store: &dyn Blobs) -> Result<Self> {
        match store.read(KEY, BLOB_MAX + 1) {
            Ok(blob) => Self::decode(&blob),
            Err(Status::Unavailable) => Ok(Self::default()),
            Err(e) => Err(e),
        }
    }
}

/// The registered Master and its ledger, or why not.
fn stored(store: &dyn Blobs) -> std::result::Result<(Master, Ledger), (Status, Outcome)> {
    let refused = |e| (e, Outcome::Refused);
    let master = Master::load_registered(store).map_err(|e| if e == Status::Unavailable { (e, Outcome::NoMaster) } else { refused(e) })?;
    let ledger = Ledger::load(store).map_err(refused)?;
    if ledger.belongs_to(&master) { Ok((master, ledger)) } else { Err(refused(Status::Invalid)) }
}

/// Records that one copy of the card was issued. It never grants a card.
pub fn confirm(store: &dyn Blobs, card: Card) -> (Status, Outcome) {
    if !fits(card) {
        return (Status::Invalid, Outcome::Refused);
    }
    let (master, mut ledger) = match stored(store) {
        Ok(both) => both,
        Err(e) => return e,
    };
    let owned = master.owned(card);
    if owned == 0 {
        return (Status::Unavailable, Outcome::NotOwned);
    }
    if ledger.issued(card) >= owned {
        return (Status::Ok, Outcome::Already);
    }
    /* issued < owned for this card and no more than owned for the others: there is room */
    ledger.cards[usize::from(ledger.count)] = card;
    ledger.count += 1;
    match ledger.encode().and_then(|b| store.write(KEY, &b)) {
        Ok(()) => (Status::Ok, Outcome::Recorded),
        Err(e) => (e, Outcome::Refused),
    }
}

/// The player takes a card without a summon: it becomes the Master's and is issued at once. Its place in the ledger; that of the
/// first one when such a card was issued before.
pub fn grant(store: &dyn Blobs, card: Card) -> Result<usize> {
    if !fits(card) {
        return Err(Status::Invalid);
    }
    let place = |ledger: &Ledger| ledger.cards().iter().position(|&c| c == card);
    let (mut master, ledger) = stored(store).map_err(|(e, _)| e)?;
    if let Some(at) = place(&ledger) {
        return Ok(at);
    }
    if master.owned(card) == 0 {
        master.add_cards(&[card])?;
        master.save(store)?;
    }
    match confirm(store, card).0 {
        Status::Ok => place(&Ledger::load(store)?).ok_or(Status::Invalid),
        e => Err(e),
    }
}

/// Gives the Master one more copy of a card (e.g. NP2-NP5 or MLB Craft Essence) and issues it at once.
/// Returns the new ledger index (the last matching position). Refuses when full or save is damaged.
pub fn grant_copy(store: &dyn Blobs, card: Card) -> Result<usize> {
    if !fits(card) {
        return Err(Status::Invalid);
    }
    let (mut master, _ledger) = stored(store).map_err(|(e, _)| e)?;
    master.add_cards(&[card])?;
    master.save(store)?;
    match confirm(store, card).0 {
        Status::Ok => Ledger::load(store)?.cards().iter().rposition(|&c| c == card).ok_or(Status::Invalid),
        e => Err(e),
    }
}

/// Owned copies not issued yet, in the Master's order.
pub fn pending(store: &dyn Blobs) -> Result<Vec<Card>> {
    let (master, ledger) = stored(store).map_err(|(e, _)| e)?;
    let cards = master.cards();
    let waiting = |&(i, &card): &(usize, &Card)| cards[..i].iter().filter(|&&c| c == card).count() >= ledger.issued(card);
    Ok(cards.iter().enumerate().filter(waiting).map(|(_, &c)| c).collect())
}

mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, give};
    use std::{
        ffi::{c_int, c_uint},
        slice,
    };

    /// # Safety
    /// `l` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_valid(l: *const Ledger) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { l.as_ref() }.is_some_and(Ledger::valid).into()
    }
    /// # Safety
    /// `l` is null or readable, `out` null or writable for `capacity` bytes, `bytes` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_encode(l: *const Ledger, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match l.as_ref() {
                Some(l) if !out.is_null() && !bytes.is_null() => l.encode().and_then(|b| give(&b, out, capacity, bytes)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `blob` is null or readable for `bytes`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_decode(blob: *const u8, bytes: u64, out: *mut Ledger) -> Status {
        if blob.is_null() || out.is_null() || bytes > BLOB_MAX as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { Ledger::decode(slice::from_raw_parts(blob, bytes as usize)).map(|l| out.write(l)).into() }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_load(s: *const ArcadeStorage, out: *mut Ledger) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if !out.is_null() => Ledger::load(s).map(|l| out.write(l)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// Both are null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_count(l: *const Ledger, card: *const Card) -> c_uint {
        // SAFETY: the caller's promise.
        unsafe { l.as_ref().zip(card.as_ref()) }.map_or(0, |(l, &c)| l.issued(c) as c_uint)
    }
    /// # Safety
    /// Both are null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_owned(m: *const Master, card: *const Card) -> c_uint {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref().zip(card.as_ref()) }.map_or(0, |(m, &c)| m.owned(c) as c_uint)
    }
    /// # Safety
    /// `s` is null or a valid storage, `card` null or readable, `outcome` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_confirm(s: *const ArcadeStorage, card: *const Card, outcome: *mut Outcome) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (status, what) = match (s.as_ref(), card.as_ref()) {
                (Some(s), Some(&card)) if s.read.is_some() && s.write.is_some() => confirm(s, card),
                _ => (Status::Invalid, Outcome::Refused),
            };
            if !outcome.is_null() {
                outcome.write(what);
            }
            status
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` null or writable for `capacity` cards, `count` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_issue_pending(s: *const ArcadeStorage, out: *mut Card, capacity: u32, count: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(s) = s.as_ref().filter(|s| s.read.is_some() && !count.is_null() && (capacity == 0 || !out.is_null())) else { return Status::Invalid };
            count.write(0);
            pending(s)
                .map(|cards| {
                    for (i, &card) in cards.iter().take(capacity as usize).enumerate() {
                        out.add(i).write(card);
                    }
                    count.write(cards.len() as u32);
                })
                .into()
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{cell::RefCell, collections::BTreeMap};

    #[derive(Default)]
    struct MemStore(RefCell<BTreeMap<Vec<u8>, Vec<u8>>>);
    impl Blobs for MemStore {
        fn read(&self, key: &CStr, max: usize) -> Result<Vec<u8>> {
            let data = self.0.borrow().get(key.to_bytes()).cloned().ok_or(Status::Unavailable)?;
            if data.len() > max { Err(Status::Invalid) } else { Ok(data) }
        }
        fn write(&self, key: &CStr, data: &[u8]) -> Result<()> {
            self.0.borrow_mut().insert(key.to_bytes().to_vec(), data.to_vec());
            Ok(())
        }
    }

    fn registered_master(count: usize) -> Master {
        let mut m = Master::default();
        let name = b"Tester";
        m.name[..name.len()].copy_from_slice(name);
        m.registration = crate::local_master::REGISTERED;
        for i in 0..count {
            m.cards[i] = Card { word0: (i % 500 + 1) as u16, word1: (i / 500) as u16 };
        }
        m.card_count = count as u16;
        m
    }

    #[test]
    fn grant_adds_new_card_and_reuses_existing() {
        let store = MemStore::default();
        let m = registered_master(0);
        m.save(&store).unwrap();

        let card = Card { word0: 130, word1: 0 };
        let at = grant(&store, card).unwrap();
        assert_eq!(at, 0);
        let m_after = Master::load_registered(&store).unwrap();
        let l_after = Ledger::load(&store).unwrap();
        assert_eq!(m_after.owned(card), 1);
        assert_eq!(l_after.issued(card), 1);
        assert_eq!(l_after.cards(), &[card]);

        // Second grant of already-issued card returns same index, no duplicate.
        assert_eq!(grant(&store, card).unwrap(), 0);
        assert_eq!(Master::load_registered(&store).unwrap().owned(card), 1);
        assert_eq!(Ledger::load(&store).unwrap().count, 1);

        // Owned-but-not-issued card issues without adding a second copy to Master.
        let unissued = Card { word0: 42, word1: 0 };
        let mut m2 = Master::load_registered(&store).unwrap();
        m2.add_cards(&[unissued]).unwrap();
        m2.save(&store).unwrap();
        assert_eq!(grant(&store, unissued).unwrap(), 1);
        assert_eq!(Master::load_registered(&store).unwrap().owned(unissued), 1);
        assert_eq!(Ledger::load(&store).unwrap().issued(unissued), 1);
    }

    #[test]
    fn grant_refuses_invalid_card_and_full_master() {
        let store = MemStore::default();
        let m = registered_master(MAX_CARDS);
        m.save(&store).unwrap();
        let before = store.0.borrow().clone();

        // Card that does not fit.
        assert_eq!(grant(&store, Card { word0: 0, word1: 0 }), Err(Status::Invalid));
        assert_eq!(grant(&store, Card { word0: 1, word1: 0x20 }), Err(Status::Invalid));
        // Master already has MAX_CARDS (3000) and does not own card 999.
        assert_eq!(grant(&store, Card { word0: 999, word1: 0 }), Err(Status::Invalid));
        assert_eq!(*store.0.borrow(), before);
    }

    #[test]
    fn grant_never_overwrites_damaged_save() {
        // Damaged master blob.
        let store = MemStore::default();
        let bad_master = b"CORRUPT-MASTER".to_vec();
        store.write(crate::local_master::KEY, &bad_master).unwrap();
        assert!(grant(&store, Card { word0: 10, word1: 0 }).is_err());
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &bad_master);
        assert!(!store.0.borrow().contains_key(KEY.to_bytes()));

        // Damaged ledger blob.
        let store = MemStore::default();
        registered_master(1).save(&store).unwrap();
        let good_master = store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap().clone();
        let bad_ledger = b"CORRUPT-LEDGER".to_vec();
        store.write(KEY, &bad_ledger).unwrap();
        assert!(grant(&store, Card { word0: 10, word1: 0 }).is_err());
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &good_master);
        assert_eq!(store.0.borrow().get(KEY.to_bytes()).unwrap(), &bad_ledger);

        // Ledger that does not belong to Master (issued more than owned).
        let store = MemStore::default();
        registered_master(0).save(&store).unwrap();
        let empty_master = store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap().clone();
        let mut mismatch = Ledger::default();
        mismatch.cards[0] = Card { word0: 7, word1: 0 };
        mismatch.count = 1;
        let mismatch_blob = mismatch.encode().unwrap();
        store.write(KEY, &mismatch_blob).unwrap();
        assert_eq!(grant(&store, Card { word0: 10, word1: 0 }), Err(Status::Invalid));
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &empty_master);
        assert_eq!(store.0.borrow().get(KEY.to_bytes()).unwrap(), &mismatch_blob);
    }

    #[test]
    fn grant_copy_reaches_np5_and_returns_new_indices() {
        let store = MemStore::default();
        registered_master(0).save(&store).unwrap();

        let card = Card { word0: 130, word1: 0 };
        let other = Card { word0: 8, word1: 0 };
        assert_eq!(grant(&store, card).unwrap(), 0);
        assert_eq!(grant(&store, other).unwrap(), 1);
        for np in 2..=5 {
            let at = grant_copy(&store, card).unwrap();
            assert_eq!(at, np);
            let m = Master::load_registered(&store).unwrap();
            let l = Ledger::load(&store).unwrap();
            assert_eq!(m.owned(card), np);
            assert_eq!(l.issued(card), np);
            assert_eq!(l.cards()[at], card);
        }
        assert_eq!(Master::load_registered(&store).unwrap().owned(other), 1);
        assert_eq!(Ledger::load(&store).unwrap().issued(other), 1);
    }

    #[test]
    fn grant_copy_refuses_invalid_card_and_full_cap() {
        let store = MemStore::default();
        registered_master(MAX_CARDS).save(&store).unwrap();
        let before = store.0.borrow().clone();

        assert_eq!(grant_copy(&store, Card { word0: 0, word1: 0 }), Err(Status::Invalid));
        assert_eq!(grant_copy(&store, Card { word0: 1, word1: 0x20 }), Err(Status::Invalid));
        assert_eq!(grant_copy(&store, Card { word0: 1, word1: 0 }), Err(Status::Invalid));
        assert_eq!(*store.0.borrow(), before);
    }

    #[test]
    fn grant_copy_never_overwrites_damaged_save() {
        let store = MemStore::default();
        let bad_master = b"CORRUPT-MASTER".to_vec();
        store.write(crate::local_master::KEY, &bad_master).unwrap();
        assert!(grant_copy(&store, Card { word0: 10, word1: 0 }).is_err());
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &bad_master);
        assert!(!store.0.borrow().contains_key(KEY.to_bytes()));

        let store = MemStore::default();
        registered_master(1).save(&store).unwrap();
        let good_master = store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap().clone();
        let bad_ledger = b"CORRUPT-LEDGER".to_vec();
        store.write(KEY, &bad_ledger).unwrap();
        assert!(grant_copy(&store, Card { word0: 1, word1: 0 }).is_err());
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &good_master);
        assert_eq!(store.0.borrow().get(KEY.to_bytes()).unwrap(), &bad_ledger);

        let store = MemStore::default();
        registered_master(0).save(&store).unwrap();
        let empty_master = store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap().clone();
        let mut mismatch = Ledger::default();
        mismatch.cards[0] = Card { word0: 7, word1: 0 };
        mismatch.count = 1;
        let mismatch_blob = mismatch.encode().unwrap();
        store.write(KEY, &mismatch_blob).unwrap();
        assert_eq!(grant_copy(&store, Card { word0: 7, word1: 0 }), Err(Status::Invalid));
        assert_eq!(store.0.borrow().get(crate::local_master::KEY.to_bytes()).unwrap(), &empty_master);
        assert_eq!(store.0.borrow().get(KEY.to_bytes()).unwrap(), &mismatch_blob);
    }
}
