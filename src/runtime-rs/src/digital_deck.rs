//! The cards a local Master can lay on the tray: those whose digital issue is recorded (contract: `src/runtime/digital_deck.h`).
use crate::{
    Status,
    blob::{ArcadeStorage, Blobs, Result},
    card_box::{self, Choice},
    local_issue::Ledger,
    local_master::{Card, Master},
};

const MAX_CARDS: usize = 30;
const SERIAL_BYTES: usize = 12;

/// `fgo_digital_card`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct DeckCard {
    pub card: Card,
    /// Its place in the issue ledger: which copy this is.
    pub issue_index: u16,
    pub serial: [u8; SERIAL_BYTES],
}
/// `fgo_digital_deck`.
#[repr(C)]
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Deck {
    pub count: u32,
    pub issued: u32,
    pub owned: u32,
    pub cards: [DeckCard; MAX_CARDS],
}

pub fn serial(profile_id: u32, issue_index: u16, card: Card) -> [u8; SERIAL_BYTES] {
    let mut s = *b"FGDC\0\0\0\0\0\0\0\0";
    s[4..8].copy_from_slice(&profile_id.to_le_bytes());
    s[8..10].copy_from_slice(&issue_index.to_le_bytes());
    s[10..].copy_from_slice(&card.word0.to_le_bytes());
    s
}
pub fn load(store: &dyn Blobs, profile_id: u32) -> Result<Deck> {
    let only_missing = |e| if e == Status::Unavailable { e } else { Status::Invalid };
    let master = Master::load_registered(store).map_err(only_missing)?;
    /* a ledger with a card the Master does not own is damaged or another Master's */
    let ledger = Ledger::load(store).ok().filter(|l| l.belongs_to(&master)).ok_or(Status::Invalid)?;
    let mut deck = Deck { issued: ledger.count.into(), owned: master.card_count.into(), ..Deck::default() };
    /* those that the player put in the tray */
    let tray = card_box::tray(ledger.cards(), Choice::load(store).ok().as_ref());
    for (to, place) in deck.cards.iter_mut().zip(tray) {
        let (i, card) = (place as u16, ledger.cards()[place]);
        *to = DeckCard { card, issue_index: i, serial: serial(profile_id, i, card) };
        deck.count += 1;
    }
    Ok(deck)
}

/// # Safety
/// `card` is null or readable, `out` writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_digital_card_serial(profile_id: u32, issue_index: u32, card: *const Card, out: *mut [u8; SERIAL_BYTES]) {
    // SAFETY: the caller's promise.
    unsafe { out.write(serial(profile_id, issue_index as u16, card.as_ref().copied().unwrap_or_default())) };
}
/// # Safety
/// `s` is null or a valid storage, `out` is null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_digital_deck_load(s: *const ArcadeStorage, profile_id: u32, out: *mut Deck) -> Status {
    // SAFETY: the caller's promise.
    unsafe {
        if out.is_null() {
            return Status::Invalid;
        }
        let deck = s.as_ref().ok_or(Status::Invalid).and_then(|s| load(s, profile_id));
        let status = deck.as_ref().map_or_else(|&e| e, |_| Status::Ok);
        out.write(deck.unwrap_or_default());
        status
    }
}
