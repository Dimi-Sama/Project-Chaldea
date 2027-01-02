//! The cards that the player keeps in the machine's tray, among all those that were issued to their Master: at most as many as
//! the tray holds. What was not chosen stays in the box; nothing is lost.
use crate::{
    Status,
    blob::{ArcadeStorage, Blobs, Result, get16, seal, unseal},
    boot_files::{
        Files,
        ffi::{fgo_boot_files_close, fgo_boot_files_open, fgo_boot_files_read},
    },
    local_issue::{self, Ledger},
    local_master::{Card, Master},
};
use std::{
    collections::HashSet,
    ffi::{CStr, CString},
    sync::Mutex,
};

pub const KEY: &CStr = c"cards.local";
const MAGIC: &[u8; 4] = b"FGCB";
const BLOB_MAX: usize = 256;
/// What the tray holds.
pub const TRAY: usize = 30;
/// Mash's first card: always there while the player has not chosen.
const MASH: u16 = 130;

/// What the player chose. The places are those of the issue ledger, which only grows.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Choice {
    /// How many cards there were then; later ones join while there is room.
    pub known: u16,
    pub places: Vec<u16>,
}
impl Choice {
    pub fn load(store: &dyn Blobs) -> Result<Self> {
        let blob = store.read(KEY, BLOB_MAX)?;
        let body = unseal(&blob, MAGIC).filter(|b| b.len() >= 4).ok_or(Status::Invalid)?;
        let (known, count) = (get16(body, 0), usize::from(get16(body, 2)));
        if count > TRAY || body.len() != 4 + 2 * count {
            return Err(Status::Invalid);
        }
        Ok(Self { known, places: (0..count).map(|i| get16(body, 4 + 2 * i)).collect() })
    }
    /// An empty choice: the player leaves it to the game.
    pub fn save(&self, store: &dyn Blobs) -> Result<()> {
        let places = &self.places[..self.places.len().min(TRAY)];
        let numbers = [self.known, places.len() as u16].into_iter().chain(places.iter().copied());
        store.write(KEY, &seal(MAGIC, &numbers.flat_map(u16::to_le_bytes).collect::<Vec<_>>()))
    }
    fn picks(&self, cards: usize) -> Vec<usize> {
        let mut picks: Vec<usize> = self.places.iter().map(|&p| p.into()).filter(|&p| p < cards).collect();
        picks.sort_unstable();
        picks.dedup();
        let room = TRAY - picks.len().min(TRAY);
        picks.extend((self.known.into()..cards).filter(|p| !self.places.contains(&(*p as u16))).take(room));
        picks
    }
}
/// Without a choice: Mash, then the newest cards, one of each before the copies.
fn newest(cards: &[Card]) -> Vec<usize> {
    if cards.len() <= TRAY {
        return (0..cards.len()).collect();
    }
    let mut seen = HashSet::new();
    let first = cards.iter().position(|c| c.word0 == MASH);
    let order = first.into_iter().chain((0..cards.len()).rev().filter(|&i| Some(i) != first));
    let (mut picks, copies): (Vec<_>, Vec<_>) = order.partition(|&i| seen.insert((cards[i].word0, cards[i].word1)));
    picks.extend(copies);
    picks.truncate(TRAY);
    picks.sort_unstable();
    picks
}
/// The places of the cards that lie in the tray, in the order they were issued in.
pub fn tray(cards: &[Card], choice: Option<&Choice>) -> Vec<usize> {
    let picks = choice.filter(|c| !c.places.is_empty()).map(|c| c.picks(cards.len())).unwrap_or_default();
    if picks.is_empty() { newest(cards) } else { picks }
}

/// Where the cards, the choice and the game's pictures are, while a game is there.
#[derive(Clone, Copy)]
struct Source {
    storage: *const ArcadeStorage,
    files: *mut Files,
    lock: unsafe extern "C" fn(u32),
}
// SAFETY: only the game's main thread follows the pointers (see `connect`); the lock of the slot is for the slot itself.
unsafe impl Send for Source {}
static SOURCE: Mutex<Option<Source>> = Mutex::new(None);
fn source() -> Option<Source> {
    *SOURCE.lock().unwrap_or_else(|e| e.into_inner())
}

/// # Safety
/// The pointers stay valid until `disconnect`, the storage may be null or change what is behind it, and the other functions of
/// this module are called by the thread that owns them.
pub unsafe fn connect(storage: *const ArcadeStorage, files: *mut Files, lock: unsafe extern "C" fn(u32)) {
    *SOURCE.lock().unwrap_or_else(|e| e.into_inner()) = Some(Source { storage, files, lock });
}
pub fn disconnect() {
    SOURCE.lock().unwrap_or_else(|e| e.into_inner()).take();
}
/// The last reading of the tray that left cards out: how many were read, and issued.
static LEFT_OUT: Mutex<Option<[u32; 2]>> = Mutex::new(None);
pub fn was_read(read: u32, issued: u32) {
    /* who chose among all of these cards knows it */
    let known = |s| Choice::load(&s).is_ok_and(|c| !c.places.is_empty() && u32::from(c.known) >= issued);
    if read < issued && !storage().is_some_and(known) {
        *LEFT_OUT.lock().unwrap_or_else(|e| e.into_inner()) = Some([read, issued]);
    }
}
/// The same, once.
pub fn left_out() -> Option<(u32, u32)> {
    LEFT_OUT.lock().unwrap_or_else(|e| e.into_inner()).take().map(|[read, issued]| (read, issued))
}
fn storage() -> Option<ArcadeStorage> {
    // SAFETY: the promise of `connect`.
    unsafe { source()?.storage.as_ref() }.copied().filter(|s| s.read.is_some() && s.write.is_some())
}
/// A game with cards is there.
pub fn connected() -> bool {
    source().is_some_and(|s| !s.files.is_null())
}
/// The issued cards of the Master who plays, and the places of those in the tray. None: nobody plays.
pub fn cards() -> Option<(Vec<Card>, Vec<usize>)> {
    let store = storage()?;
    let master = Master::load_registered(&store).ok()?;
    let ledger = Ledger::load(&store).ok().filter(|l| l.belongs_to(&master))?;
    let cards = ledger.cards().to_vec();
    let tray = tray(&cards, Choice::load(&store).ok().as_ref());
    Some((cards, tray))
}
pub fn choose(choice: &Choice) -> bool {
    storage().is_some_and(|store| choice.save(&store).is_ok())
}
/// Gives the Master who plays a card that they have not summoned; its place among the issued ones.
pub fn add(number: u16) -> Option<usize> {
    local_issue::grant(&storage()?, Card { word0: number, word1: 0 }).ok()
}
/// Gives the Master who plays one more copy of a card (NP2-NP5 / MLB CE); its new place among the issued ones.
pub fn add_copy(card: Card) -> Option<usize> {
    local_issue::grant_copy(&storage()?, card).ok()
}
/// A file of the game, up to `most` bytes.
pub fn read(path: &str, most: usize) -> Option<Vec<u8>> {
    #[cfg(test)]
    if let Ok(rom) = std::env::var("FGO_TEST_ROM") {
        return std::fs::read(path.replacen("rom", &rom, 1)).ok();
    }
    let from = source().filter(|s| !s.files.is_null())?;
    let path = CString::new(path).ok()?;
    let mut data = Vec::new();
    // SAFETY: the promise of `connect`; no other thread uses the files while their lock is held.
    unsafe {
        (from.lock)(1);
        let file = fgo_boot_files_open(from.files, path.as_ptr(), c"rb".as_ptr());
        if !file.is_null() {
            let mut part = vec![0u8; 1 << 18];
            while data.len() <= most {
                match fgo_boot_files_read(file, part.as_mut_ptr().cast(), 1, part.len() as u64) {
                    0 => break,
                    bytes => data.extend_from_slice(&part[..bytes as usize]),
                }
            }
            fgo_boot_files_close(file);
        }
        (from.lock)(0);
    }
    (!data.is_empty() && data.len() <= most).then_some(data)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;

    #[derive(Default)]
    struct One(RefCell<Option<Vec<u8>>>);
    impl Blobs for One {
        fn read(&self, _: &CStr, _: usize) -> Result<Vec<u8>> {
            self.0.borrow().clone().ok_or(Status::Unavailable)
        }
        fn write(&self, _: &CStr, data: &[u8]) -> Result<()> {
            self.0.replace(Some(data.to_vec()));
            Ok(())
        }
    }
    fn cards(numbers: impl IntoIterator<Item = u16>) -> Vec<Card> {
        numbers.into_iter().map(|word0| Card { word0, word1: 0 }).collect()
    }

    #[test]
    fn few_cards_are_all_there() {
        assert_eq!(tray(&cards([130, 8, 8]), None), [0, 1, 2]);
        assert_eq!(tray(&[], None), [0usize; 0]);
    }
    #[test]
    fn without_a_choice_the_newest_and_mash() {
        let many = cards([130].into_iter().chain(1..=40));
        let picks = tray(&many, None);
        assert_eq!(picks.len(), TRAY);
        assert_eq!((picks[0], picks[1], picks[29]), (0, 12, 40));
        /* copies only when there is room */
        let copies = cards((1..=20).chain([5; 25]));
        let picks = tray(&copies, None);
        assert!((0..4).chain(5..20).all(|i| picks.contains(&i)) && picks.len() == TRAY && picks.contains(&44));
    }
    #[test]
    fn a_choice_is_kept_and_new_cards_join() {
        let store = One::default();
        assert_eq!(Choice::load(&store), Err(Status::Unavailable));
        let choice = Choice { known: 40, places: vec![3, 1, 39] };
        choice.save(&store).unwrap();
        let back = Choice::load(&store).unwrap();
        assert_eq!(back, choice);
        assert_eq!(tray(&cards(0..40), Some(&back)), [1, 3, 39]);
        assert_eq!(tray(&cards(0..42), Some(&back)), [1, 3, 39, 40, 41]);
        assert_eq!(tray(&cards(0..99), Some(&back)).len(), TRAY);
        /* another ledger, or none chosen */
        assert_eq!(tray(&cards(0..1), Some(&back)), [0]);
        assert_eq!(tray(&cards(0..3), Some(&Choice::default())), [0, 1, 2]);
    }
    #[test]
    fn damaged_choices_are_refused() {
        let store = One::default();
        Choice { known: 9, places: vec![1, 2] }.save(&store).unwrap();
        let good = store.0.borrow().clone().unwrap();
        for at in 0..good.len() {
            let mut bad = good.clone();
            bad[at] ^= 0x41;
            store.0.replace(Some(bad));
            assert!(Choice::load(&store).is_err(), "{at}");
        }
    }
}
