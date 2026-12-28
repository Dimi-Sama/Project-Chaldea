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
