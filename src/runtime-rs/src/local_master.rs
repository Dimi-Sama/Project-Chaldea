//! The local Master record: name, gender and owned cards (contract: `src/runtime/local_master.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get16, seal, unseal},
};
use std::ffi::CStr;

pub const KEY: &CStr = c"master.local";
/// The game itself only limits how many cards it draws in one session; a Master may have all of these.
pub const MAX_CARDS: usize = 3000;
pub const MAX_BATCH: usize = 10;
const NAME_CHARS: usize = 12;
pub const NAME_BYTES: usize = 48;
const BLOB_MAX: usize = 4 + 4 + 1 + NAME_BYTES + 1 + 1 + 2 + 4 * MAX_CARDS + 4;
const MAGIC: &[u8; 4] = b"FMST";
const FEMALE: u8 = 1;
pub const REGISTERED: u8 = 1;

/// `fgo_master_card`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Card {
    pub word0: u16,
    pub word1: u16,
}
impl Card {
    pub fn read(b: &[u8]) -> Self {
        Self { word0: get16(b, 0), word1: get16(b, 2) }
    }
    pub fn bytes(self) -> [u8; 4] {
        let ([a, b], [c, d]) = (self.word0.to_le_bytes(), self.word1.to_le_bytes());
        [a, b, c, d]
    }
}

/// `fgo_local_master`.
#[repr(C)]
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Master {
    /// UTF-8, ends with a NUL.
    pub name: [u8; NAME_BYTES + 1],
    pub gender: u8,
    pub registration: u8,
    pub zero: u8,
    pub card_count: u16,
    pub cards: [Card; MAX_CARDS],
}
impl Default for Master {
    fn default() -> Self {
        Self { name: [0; NAME_BYTES + 1], gender: 0, registration: 0, zero: 0, card_count: 0, cards: [Card::default(); MAX_CARDS] }
    }
}

impl Master {
    pub fn name(&self) -> &[u8] {
        self.name.split(|&c| c == 0).next().unwrap_or_default()
    }
    pub fn cards(&self) -> &[Card] {
        &self.cards[..usize::from(self.card_count).min(MAX_CARDS)]
    }
    pub fn owned(&self, card: Card) -> usize {
        self.cards().iter().filter(|&&c| c == card).count()
    }
    pub fn valid(&self) -> bool {
        let name = self.name();
        name.len() <= NAME_BYTES
            && str::from_utf8(name).is_ok_and(|n| (1..=NAME_CHARS).contains(&n.chars().count()) && !n.chars().any(char::is_control))
            && self.gender <= FEMALE
            && self.registration <= REGISTERED
            && usize::from(self.card_count) <= MAX_CARDS
            && (self.card_count == 0 || self.registration == REGISTERED)
    }
    pub fn encode(&self) -> Result<Vec<u8>> {
        if !self.valid() {
            return Err(Status::Invalid);
        }
        let name = self.name();
        let mut b = vec![name.len() as u8];
        b.extend(name);
        b.extend([self.gender, self.registration]);
        b.extend(self.card_count.to_le_bytes());
        b.extend(self.cards().iter().flat_map(|c| c.bytes()));
        Ok(seal(MAGIC, &b))
    }
    pub fn decode(blob: &[u8]) -> Result<Self> {
        let read = || {
            let (&n, b) = unseal(blob, MAGIC)?.split_first()?;
            let n = usize::from(n);
            if n > NAME_BYTES || b.len() < n + 4 {
                return None;
            }
            let (name, b) = b.split_at(n);
            let (card_count, cards) = (get16(b, 2), &b[4..]);
            if usize::from(card_count) > MAX_CARDS || cards.len() != 4 * usize::from(card_count) {
                return None;
            }
            let mut m = Self { gender: b[0], registration: b[1], card_count, ..Self::default() };
            m.name[..n].copy_from_slice(name);
            for (to, from) in m.cards.iter_mut().zip(cards.as_chunks::<4>().0) {
                *to = Card::read(from);
            }
            m.valid().then_some(m)
        };
        read().ok_or(Status::Invalid)
    }
    /// One summon's cards, all or none.
    pub fn add_cards(&mut self, cards: &[Card]) -> Result<()> {
        let have = usize::from(self.card_count);
        if !self.valid() || self.registration != REGISTERED || !(1..=MAX_BATCH).contains(&cards.len()) || have + cards.len() > MAX_CARDS {
            return Err(Status::Invalid);
        }
        self.cards[have..have + cards.len()].copy_from_slice(cards);
        self.card_count += cards.len() as u16;
        Ok(())
    }
    /// `Unavailable`: no Master yet; `Invalid`: damaged.
    pub fn load(store: &dyn Blobs) -> Result<Self> {
        Self::decode(&store.read(KEY, BLOB_MAX + 1)?)
    }
    /// A Master whose registration is not complete counts as none.
    pub fn load_registered(store: &dyn Blobs) -> Result<Self> {
        Self::load(store).and_then(|m| if m.registration == REGISTERED { Ok(m) } else { Err(Status::Unavailable) })
    }
    /// Damaged or unreadable data is never overwritten.
    pub fn save(&self, store: &dyn Blobs) -> Result<()> {
        let blob = self.encode()?;
        match Self::load(store) {
            Ok(_) | Err(Status::Unavailable) => store.write(KEY, &blob),
            Err(e) => Err(e),
        }
    }
    /// Name and gender before the registration is complete. True when a registered Master was there and is kept.
    pub fn save_provisional(store: &dyn Blobs, name: &[u8], gender: u32) -> Result<bool> {
        if gender > u32::from(FEMALE) || name.len() > NAME_BYTES {
            return Err(Status::Invalid);
        }
        let mut m = Self { gender: gender as u8, ..Self::default() };
        m.name[..name.len()].copy_from_slice(name);
        if !m.valid() {
            return Err(Status::Invalid);
        }
        match Self::load(store) {
            Ok(old) if old.registration == REGISTERED => Ok(true),
            Ok(_) | Err(Status::Unavailable) => m.save(store).map(|()| false),
            Err(e) => Err(e),
        }
    }
}

mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, give};
    use std::{
        ffi::{c_char, c_int},
        slice,
    };

    /// # Safety
    /// `m` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_valid(m: *const Master) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { m.as_ref() }.is_some_and(Master::valid).into()
    }
    /// # Safety
    /// `m` is null or readable, `out` null or writable for `capacity` bytes, `bytes` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_encode(m: *const Master, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match m.as_ref() {
                Some(m) if !out.is_null() && !bytes.is_null() => m.encode().and_then(|b| give(&b, out, capacity, bytes)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `blob` is null or readable for `bytes`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_decode(blob: *const u8, bytes: u64, out: *mut Master) -> Status {
        if blob.is_null() || out.is_null() || bytes > BLOB_MAX as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { Master::decode(slice::from_raw_parts(blob, bytes as usize)).map(|m| out.write(m)).into() }
    }
    /// # Safety
    /// `m` is null or writable, `cards` null or readable for `count` cards outside `m`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_add_cards(m: *mut Master, cards: *const Card, count: u32) -> Status {
        if cards.is_null() || count as usize > MAX_BATCH {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { m.as_mut().ok_or(Status::Invalid).and_then(|m| m.add_cards(slice::from_raw_parts(cards, count as usize))).into() }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_load(s: *const ArcadeStorage, out: *mut Master) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if !out.is_null() => Master::load(s).map(|m| out.write(m)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `m` null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_save(s: *const ArcadeStorage, m: *const Master) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match (s.as_ref(), m.as_ref()) {
                (Some(s), Some(m)) if s.write.is_some() => m.save(s).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `name` null or a C string, `kept` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_save_provisional(s: *const ArcadeStorage, name: *const c_char, gender: u32, kept: *mut c_int) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if let Some(kept) = kept.as_mut() {
                *kept = 0;
            }
            let Some(s) = s.as_ref().filter(|s| s.read.is_some() && s.write.is_some() && !name.is_null()) else { return Status::Invalid };
            Master::save_provisional(s, CStr::from_ptr(name).to_bytes(), gender)
                .map(|was| {
                    if let Some(kept) = kept.as_mut() {
                        *kept = was.into();
                    }
                })
                .into()
        }
    }
}
