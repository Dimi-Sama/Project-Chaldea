//! The PC-native card pool, the starter draw and the registration of a new Master (contract: `src/runtime/local_summon.h`).
use crate::{
    Status,
    blob::{Blobs, Result},
    local_master::{Card, MAX_BATCH, Master, REGISTERED},
};
use std::sync::OnceLock;

/// `fgo_summon_entry`: a card, and its Servant.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Entry {
    pub trading_card_id: u16,
    pub unique_id: u16,
}
static POOL: OnceLock<Vec<Entry>> = OnceLock::new();

/// The cards that can be drawn, by number. None before `set_pool`.
pub fn pool() -> &'static [Entry] {
    POOL.get().map_or(&[], Vec::as_slice)
}
/// Once in a program, from the player's game (`card_master.rs`): enough cards for the largest draw, by number, each once.
pub fn set_pool(cards: Vec<Entry>) -> Result<()> {
    let numbered = cards.iter().all(|e| (1..=0x3fff).contains(&e.trading_card_id)) && cards.is_sorted_by(|a, b| a.trading_card_id < b.trading_card_id);
    if cards.len() < MAX_BATCH || !numbered || *POOL.get_or_init(|| cards.clone()) != cards {
        return Err(Status::Invalid);
    }
    ffi::publish();
    Ok(())
}

/// The words fit the fields of the game's card record. Not a pool test.
pub fn fits(card: Card) -> bool {
    (1..=0x3fff).contains(&card.word0) && card.word1 <= 0x1f
}
/// The Servant of a pool card.
pub fn servant(card_id: u16) -> Option<u16> {
    pool().binary_search_by_key(&card_id, |e| e.trading_card_id).ok().map(|i| pool()[i].unique_id)
}
pub fn valid(card: Card) -> bool {
    fits(card) && servant(card.word0).is_some()
}
pub fn mix(mut x: u32) -> u32 {
    x = (x ^ (x >> 16)).wrapping_mul(0x7feb_352d);
    x = (x ^ (x >> 15)).wrapping_mul(0x846c_a68b);
    x ^ (x >> 16)
}
/// `count` different pool cards, of which there are enough: for each number from 1 its place by `hash`, or the next free one.
pub fn draw(count: usize, hash: impl Fn(u32) -> u32) -> Vec<Card> {
    let pool = pool();
    let mut used: Vec<usize> = Vec::new();
    for i in 1..=count as u32 {
        let mut at = hash(i) as usize % pool.len();
        while used.contains(&at) {
            at = (at + 1) % pool.len();
        }
        used.push(at);
    }
    used.into_iter().map(|at| Card { word0: pool[at].trading_card_id, word1: 0 }).collect()
}
pub fn starter(seed: u32, count: usize) -> Result<Vec<Card>> {
    if !(1..=MAX_BATCH).contains(&count) || pool().is_empty() {
        return Err(Status::Invalid);
    }
    Ok(draw(count, |i| mix(seed ^ 0x9e37_79b9u32.wrapping_mul(i))))
}
/// What the game's card stamps are made of here: this installation's local number, no machine's identity.
pub fn stamp_source(id: u32) -> [u8; 12] {
    let mut stamp = *b"FGOPC-LS\0\0\0\0";
    stamp[8..].copy_from_slice(&id.to_le_bytes());
    stamp
}
/// The immediate of "mov eax, imm32; mov [rsp+0x30], ax".
pub fn first_presented(code: &[u8; 10]) -> Option<u32> {
    let value = code[1..5].try_into().ok().map(u32::from_le_bytes);
    value.filter(|_| code[0] == 0xb8 && code[5..] == [0x66, 0x89, 0x44, 0x24, 0x30])
}
/// The card the original first summon shows, when it is one of the pool.
pub fn first(presented: u32) -> Result<Card> {
    u16::try_from(presented).map(|word0| Card { word0, word1: 0 }).ok().filter(|&c| valid(c)).ok_or(Status::Invalid)
}

/// Completes the registration of the stored provisional Master with its first cards. True: it was registered already.
pub fn register(store: &dyn Blobs, cards: &[Card]) -> Result<bool> {
    if !(1..=MAX_BATCH).contains(&cards.len()) || !cards.iter().all(|&c| valid(c)) {
        return Err(Status::Invalid);
    }
    let mut m = Master::load(store)?;
    if m.registration == REGISTERED {
        return Ok(true);
    }
    m.registration = REGISTERED;
    m.add_cards(cards)?;
    m.save(store)?;
    Ok(false)
}

mod ffi {
    use super::*;
    use crate::blob::ArcadeStorage;
    use std::{
        ffi::c_int,
        ptr::null_mut,
        slice,
        sync::atomic::{AtomicPtr, AtomicU32, Ordering},
    };

    /// The pool, as C reads it.
    #[unsafe(no_mangle)]
    pub static fgo_summon_catalog: AtomicPtr<Entry> = AtomicPtr::new(null_mut());
    #[unsafe(no_mangle)]
    pub static fgo_summon_catalog_count: AtomicU32 = AtomicU32::new(0);
    pub(super) fn publish() {
        fgo_summon_catalog.store(pool().as_ptr().cast_mut(), Ordering::Release);
        fgo_summon_catalog_count.store(pool().len() as u32, Ordering::Release);
    }

    /// # Safety
    /// `cards` is null or `count` readable entries.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_catalog_set(cards: *const Entry, count: u32) -> Status {
        if cards.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        set_pool(unsafe { slice::from_raw_parts(cards, count as usize) }.to_vec()).into()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_summon_catalog_has(id: u16) -> c_int {
        servant(id).is_some().into()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_summon_words_fit(word0: u16, word1: u16) -> c_int {
        fits(Card { word0, word1 }).into()
    }
    /// # Safety
    /// `card` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_card_valid(card: *const Card) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { card.as_ref() }.is_some_and(|&c| valid(c)).into()
    }
    /// # Safety
    /// `out` is null or writable for `count` cards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_starter(seed: u32, count: u32, out: *mut Card) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise; there are `count` cards.
        starter(seed, count as usize).map(|cards| unsafe { std::ptr::copy_nonoverlapping(cards.as_ptr(), out, cards.len()) }).into()
    }
    /// # Safety
    /// `code` is null or 10 readable bytes, `presented` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_first_presented(code: *const [u8; 10], presented: *mut u32) -> c_int {
        // SAFETY: the caller's promise.
        unsafe {
            match code.as_ref().and_then(first_presented) {
                Some(value) if !presented.is_null() => {
                    presented.write(value);
                    1
                }
                _ => 0,
            }
        }
    }
    /// # Safety
    /// `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_first(presented: u32, count: u32, out: *mut Card) -> Status {
        if out.is_null() || count != 1 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        first(presented).map(|c| unsafe { out.write(c) }).into()
    }
    /// # Safety
    /// `out` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_summon_local_stamp_source(id: u32, out: *mut [u8; 12]) {
        // SAFETY: the caller's promise.
        unsafe { out.write(stamp_source(id)) };
    }
    /// # Safety
    /// `s` is null or a valid storage, `cards` null or readable for `count` cards, `kept` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_master_register(s: *const ArcadeStorage, cards: *const Card, count: u32, kept: *mut c_int) -> Status {
        // SAFETY: the caller's promise; no more than a batch is looked at.
        unsafe {
            let result = match s.as_ref() {
                Some(s) if !cards.is_null() && count as usize <= MAX_BATCH => register(s, slice::from_raw_parts(cards, count as usize)),
                _ => Err(Status::Invalid),
            };
            if !kept.is_null() {
                kept.write((result == Ok(true)).into());
            }
            result.map(|_| ()).into()
        }
    }
}
