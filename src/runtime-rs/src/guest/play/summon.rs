//! The first summon of a new player. The game asks for one card and its server makes the card's stamp (11.51: nothing is printed
//! any more, so the summon screen's adapter prepares nothing). Here the answer is the local policy's; the game's own handlers take
//! it. The Master is registered only when they have the card and the registration has gone on from it.
//! The cards after a sortie still go through the adapter (sortie.rs).
use super::{Play, Turn, image, number, say};
use crate::{
    boot_files::ffi::*,
    card_master,
    local_issue::{self, Ledger},
    local_master::{Card, Master},
    local_summon,
};
use std::cell::{Cell, RefCell};

const MANAGER: u64 = image(0x1c9_0af0);
/// The instruction that names the card which the first summon shows.
const SHOWN: u64 = image(0x88_72df);
/// What the adapter is doing: it wants an answer; it has taken it.
pub(super) const PREPARED: u8 = 10;
pub(super) const ACCEPTED: u8 = 0x14;

#[derive(Default)]
pub(super) struct State {
    asked: Cell<bool>,
    /// What the game accepted.
    accepted: RefCell<Option<Vec<Card>>>,
    pub committed: Cell<bool>,
}
impl State {
    pub fn reset(&self) {
        self.asked.set(false);
        self.accepted.take();
        self.committed.set(false);
    }
}

/// The cards that can be drawn, from the game's own table in the installation. Once, before the game asks for any.
pub(super) fn read_pool(play: &Play) {
    let files = play.host.files;
    if files.is_null() || !local_summon::pool().is_empty() {
        return;
    }
    let mut archive = Vec::new();
    // SAFETY: the promise of `fgo_play_create`: the files are there, and no other thread uses them with their lock held.
    unsafe {
        (play.host.files_lock)(1);
        let file = fgo_boot_files_open(files, card_master::PATH.as_ptr(), c"rb".as_ptr());
        if !file.is_null() {
            let mut part = vec![0u8; 1 << 16];
            while archive.len() <= card_master::MOST_BYTES {
                match fgo_boot_files_read(file, part.as_mut_ptr().cast(), 1, part.len() as u64) {
                    0 => break,
                    bytes => archive.extend_from_slice(&part[..bytes as usize]),
                }
            }
            fgo_boot_files_close(file);
        }
        (play.host.files_lock)(0);
    }
    let read = card_master::read(&archive).is_some_and(|cards| local_summon::set_pool(cards).is_ok());
    say!(
        play,
        "portable.summon.pool {} base Servant card(s) from the installation's card table{}",
        local_summon::pool().len(),
        if read { "" } else { ": NOT READ, no card can be granted (rom/mst_data/arms_mst_trc.farc)" }
    );
}

/// The adapter's cards: 0xa0 bytes for each. Null when there is no adapter.
pub(super) fn adapter(t: Turn) -> u64 {
    match t.call(0xde_3a90, &[]) {
        0 => 0,
        adapter => t.get64(adapter + 0x50),
    }
}
pub(super) const CARD: u64 = 0xa0;
/// The stamp that the adapter made for one of its cards.
pub(super) fn stamp(t: Turn, adapter: u64, i: u64) -> [u8; 12] {
    t.bytes(adapter + 0x114 + CARD * i)
}
/// An answer for one card, at `at`: the game's empty one, with a stamp and the card.
pub(super) fn element(t: Turn, at: u64, stamp: [u8; 12], card: Card) {
    t.call(0xde_1f30, &[at]);
    t.write(at, &stamp);
    t.write(at + 0xc, &card.bytes());
}
/// The card that the adapter keeps after it was answered.
pub(super) fn kept(t: Turn, adapter: u64, i: u64) -> Card {
    t.card(adapter + 0x156 + CARD * i)
}

/// The stamps begin with something of the machine's: here, of this installation's.
pub(super) fn stamp_source(t: Turn) -> bool {
    if !t.called_by(0xde_50c0, 0xa2) {
        return false;
    }
    let to = t.this();
    t.write(to, &local_summon::stamp_source(t.play.seed()));
    if !t.play.noted.stamp.replace(true) {
        say!(
            t,
            "portable.summon.stamp_source adapter stamp builder answered with the install-scoped local value (not a keychip / machine identity); getter 0x24ef20 not entered; pass={}",
            t.pass()
        );
    }
    t.answer(to)
}
/// The request is not sent: the next question is answered.
pub(super) fn ask(t: Turn) -> bool {
    if t.this() != MANAGER {
        return false;
    }
    t.call_slot(MANAGER, 8, &[MANAGER]); /* what the game does before it sends */
    t.set32(MANAGER + 0x90, 600);
    t.set8(MANAGER + 0x94, 0);
    t.set32(MANAGER + 0x100, 0);
    t.play.summon.asked.set(true);
    say!(t, "portable.summon.start pd_registration request armed locally (no module-7 request built or sent); pass={}", t.pass());
    t.answer(1)
}

/// The card that the game's own first summon shows, or a drawn one.
fn policy(t: Turn) -> Option<(Card, bool)> {
    let play = t.play;
    if !play.choices.drawn_starter {
        let shown = local_summon::first_presented(&t.bytes(SHOWN));
        if let Some(card) = shown.and_then(|shown| local_summon::first(shown).ok()) {
            return Some((card, true));
        }
        say!(
            t,
            "portable.summon.policy the first-summon screen's card could not be used (instruction read={} value={}): PC-native draw instead",
            i32::from(shown.is_some()),
            shown.unwrap_or(0)
        );
    }
    local_summon::starter(play.seed(), 1).ok().and_then(|cards| Some((*cards.first()?, false)))
}
pub(super) fn answer(t: Turn) -> bool {
    let play = t.play;
    if t.this() != MANAGER || !play.summon.asked.replace(false) {
        return false;
    }
    let Some((card, shown)) = policy(t) else {
        say!(t, "portable.summon.refused starter policy refused");
        return t.answer(1);
    };
    say!(
        t,
        "portable.summon.policy {}: card {}/{} for local profile {:08x}",
        if shown { "the card the original first-summon screen presents (image 0x8872df)" } else { "PC-native draw (not the original's card)" },
        card.word0,
        card.word1,
        play.seed()
    );
    t.with_room(0, |room| {
        t.set64(MANAGER + 0x110, t.get64(MANAGER + 0x108)); /* the answer's list: empty */
        element(t, room, local_summon::stamp_source(play.seed()), card);
        t.call(0x8c_c870, &[MANAGER + 0x108, room]);
    });
    t.set32(MANAGER + 0x100, 1); /* the server's word for success */
    t.call_slot(MANAGER, 9, &[MANAGER]);
    t.call_slot(MANAGER, 10, &[MANAGER]);
    /* what the registration reads next: how it went, then the card */
    let result = t.call(0xae_9030, &[]);
    let (status, kept) = if result != 0 { (t.get32(result), t.bytes::<4>(result + 0x14)) } else { (0, [0; 4]) };
    say!(
        t,
        "portable.summon.answer local first summon ({}): result status {status} (2 = accepted), card {}/{}; pass={}",
        if shown { "original presentation card" } else { "PC-native draw" },
        u16::from_le_bytes([kept[0], kept[1]]),
        u16::from_le_bytes([kept[2], kept[3]]),
        t.pass()
    );
    if status == 2 && kept == card.bytes() {
        play.summon.accepted.replace(Some(vec![card]));
    }
    t.answer(1)
}

/// The first card is never printed in 11.51, so that nothing would lay it on the tray: it is the Master's from the start. Also
/// for a Master of an earlier version, who does not have it there yet.
pub(super) fn issue_first(play: &Play) {
    let Some(storage) = play.storage() else { return };
    let Ok(master) = Master::load_registered(storage) else { return };
    let Some(&card) = master.cards().first() else { return };
    if !Ledger::load(storage).is_ok_and(|ledger| ledger.issued(card) == 0) {
        return;
    }
    let (status, _) = local_issue::confirm(storage, card);
    say!(play, "portable.issue.first card={}/{} is on the tray from now on: status {}", card.word0, card.word1, status as u32);
}

/// The registration goes on from the summon (state 11) only with an accepted result: from then on the Master is saved.
pub(super) fn register(play: &Play, state: u32) {
    let summon = &play.summon;
    if summon.committed.get() || !(0xc..=0x12).contains(&state) {
        return;
    }
    let Some(cards) = summon.accepted.borrow().clone() else { return };
    summon.committed.set(true);
    let Some(storage) = play.storage() else {
        return say!(play, "portable.summon.commit: no local storage bound; nothing saved");
    };
    let kept = local_summon::register(storage, &cards);
    issue_first(play);
    let back = Master::load(storage);
    let status = number(&back);
    let name = back.as_ref().map_or("(none)".into(), |m| String::from_utf8_lossy(m.name()).into_owned());
    let back = back.unwrap_or_default();
    let first = back.cards().first().copied().unwrap_or_default();
    say!(
        play,
        "portable.summon.commit card_entry_state=0x{state:x} register status={} kept={}; reload status={status} registration={} cards={} first={}/{} name={name}",
        number(&kept),
        i32::from(kept == Ok(true)),
        back.registration,
        back.card_count,
        first.word0,
        first.word1
    );
}
