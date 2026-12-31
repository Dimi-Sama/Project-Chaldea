//! The Master's cards, without paper: a card that the cabinet would print is issued in the Master's ledger, and the tray of the
//! party screen holds the issued ones. The game checks, sorts and resolves them itself.
use super::{Turn, few, image, say};
use crate::{
    Status, card_box, digital_deck,
    local_issue::{self, Outcome},
};

/// The print job, and the printers' state.
const JOB: u64 = image(0x1f1_2a68);
const PRINTERS: u64 = image(0x1f1_2ab4);
const SUMMON_TABLE: u64 = image(0x14e_c1d0);
const MOST_QUEUED: u32 = 20;
/// The task that would read the cabinet's tray.
const TRAY: u64 = image(0x1c5_5250);

/// The game is about to print a card. There is no printer, so its job has ended without one, and the card would stay the first in
/// the queue for ever. When the Master owns it, the game's own function for a printed card runs. Then the original goes on.
pub(super) fn issue(t: Turn) {
    let play = t.play;
    if !t.called_by(0xde_0a10, 0x511) {
        return;
    }
    let pass = t.pass();
    let refuse = |why: &str, a: u32, b: u32| {
        if few(&play.noted.refusals, 8) {
            say!(t, "portable.issue.refused {why} ({a}, {b}): the card stays queued; pass={pass}");
        }
    };
    if t.asks(0xdd_f600, &[]) {
        return refuse("a printer task is running: the original print path is not served", 0, 0);
    }
    let job = t.get64(JOB);
    if job == 0 {
        return refuse("no print job", 0, 0);
    }
    let (state, printers) = (t.get32(job + 0x80), t.get32(PRINTERS));
    if state != 10 || printers != 0 || t.get8(job + 0x188) != 0 {
        return refuse("the print job did not end as the printerless job does", state, printers);
    }
    let summon = t.call(0xde_3a90, &[]);
    let data = if summon != 0 { t.get64(summon + 0x50) } else { 0 };
    if data == 0 || t.get64(summon) != SUMMON_TABLE {
        return refuse("no summon queue object", 0, 0);
    }
    let queued = t.get32(data + 0xd84);
    if !(1..=MOST_QUEUED).contains(&queued) {
        return refuse("the summon queue is empty or malformed", queued, 0);
    }
    let head = data + 0xd88;
    let stamps = t.bytes::<12>(job + 0x99).into_iter().zip(t.bytes::<12>(head + 0x10));
    if let Some((i, _)) = (0..).zip(stamps).find(|(_, (a, b))| a != b) {
        return refuse("the print job is not for the first queued card", i, queued);
    }
    let card = t.card(head + 0x52);
    let (word0, word1) = (card.word0, card.word1);
    let Some(storage) = play.storage() else {
        return refuse("no local storage bound", word0.into(), word1.into());
    };
    let (status, outcome) = local_issue::confirm(storage, card);
    if matches!(status, Status::Invalid | Status::Unavailable) {
        let why = match outcome {
            Outcome::NotOwned => "the local Master does not own this card",
            Outcome::NoMaster => "no registered local Master",
            _ => "damaged local data or a card that cannot be stored",
        };
        return refuse(why, word0.into(), word1.into());
    }
    if status != Status::Ok {
        say!(
            t,
            "portable.issue.ledger_write_failed status={} card={word0}/{word1}: ownership is already saved with the Master; the issue stays pending in the ledger and is confirmed again next time",
            status as u32
        );
    }
    let history = t.get32(data + 0x1a08);
    let unit = t.call_slot(summon, 17, &[summon]);
    t.with_room(0, |time| {
        t.clear(time, 0x40);
        t.call(0x28_3500, &[time]); /* now */
        t.call_slot(unit, 8, &[unit, time]); /* printed */
    });
    if few(&play.noted.issues, 32) {
        let ledger = match outcome {
            _ if status != Status::Ok => "WRITE FAILED",
            Outcome::Recorded => "recorded",
            _ => "already recorded",
        };
        say!(
            t,
            "portable.issue.done card={word0}/{word1} ledger={ledger} queue {queued}->{} history {history}->{} (original completion 0xde4b40; nothing printed); pass={pass}",
            t.get32(data + 0xd84),
            t.get32(data + 0x1a08)
        );
    }
}

/// The deck manager's questions to the tray's reader: is it there, is it well, is it ready, and which cards.
pub(super) fn tray(t: Turn, function: u32) -> bool {
    let play = t.play;
    if play.stored().is_none() || !play.choices.deck || t.this() != TRAY || !t.called_by(0xdd_a690, 0x36d) {
        return false;
    }
    if play.counts.get().deck_bound == 0 {
        play.count(|c| c.deck_bound = 1);
        say!(t, "portable.deck bound: the deck manager's reader questions are answered from the local Master's issued cards; pass={}", t.pass());
    }
    match function {
        0x7e_7100 => cards(t),
        0x7e_76a0 => t.answer(0), /* no fault */
        _ => t.answer(1),
    }
}
/// The list of the cards that were read: the game's own list, of entries that its own functions make.
fn cards(t: Turn) -> bool {
    let play = t.play;
    let pass = t.pass();
    let list = t.m.general(super::super::eh::machine::RDX);
    let deck = play.stored().map_or(Err(Status::Invalid), |s| digital_deck::load(s, play.seed()));
    if let Err(e) = deck {
        let why = if e == Status::Unavailable { "no registered local Master" } else { "damaged local Master or issue ledger" };
        say!(t, "portable.deck.read no cards presented: {why} (status {}); pass={pass}", e as u32);
    }
    let deck = deck.unwrap_or_default();
    card_box::was_read(deck.count, deck.issued);
    play.count(|c| (c.deck_reads, c.deck_cards, c.deck_issued, c.deck_owned) = (c.deck_reads.wrapping_add(1), 0, deck.issued, deck.owned));
    t.clear(list, 16);
    let head = t.call(0x56_f110, &[list, 0, 0]);
    t.set64(list, head);
    t.with_room(0, |entry| {
        for (i, given) in deck.cards.iter().take(deck.count as usize).enumerate() {
            let (record, card) = (entry + 0x16, given.card);
            t.clear(entry, 0x28);
            t.call(0xc2_99f0, &[entry]); /* an empty entry */
            t.call(0xc2_9bd0, &[entry]); /* of a card */
            t.write(entry, &given.serial);
            t.call(0xdd_c9d0, &[record, card.word0.into()]);
            t.call(0xdd_ca70, &[record, card.word1.into()]);
            t.call(0xdd_c3d0, &[record]); /* its checksum */
            let back = t.card(record);
            if !t.asks(0xc2_9b50, &[entry]) || back != card {
                play.count(|c| c.deck_refused = c.deck_refused.wrapping_add(1));
                say!(
                    t,
                    "portable.deck.refused card {}/{} (issue {}): the image's own validity test or read-back ({}/{}) does not accept the built entry; not presented",
                    card.word0,
                    card.word1,
                    given.issue_index,
                    back.word0,
                    back.word1
                );
                continue;
            }
            /* a node with a copy of the entry, at the end of the list */
            let node = t.call(0x56_b370, &[list, head, t.get64(head + 8), entry]);
            t.set64(list + 8, t.get64(list + 8).wrapping_add(1));
            t.set64(head + 8, node);
            t.set64(t.get64(node + 8), node);
            play.count(|c| c.deck_cards += 1);
            if i < 8 {
                say!(
                    t,
                    "portable.deck.card presented: words {}/{}, issue {}, record kind {}",
                    card.word0,
                    card.word1,
                    given.issue_index,
                    t.get8(entry + 0x18) & 15
                );
            }
        }
    });
    let counts = play.counts.get();
    say!(
        t,
        "portable.deck.read #{}: {} card(s) presented to the original deck manager (issued {}, owned {}{}); pass={pass}",
        counts.deck_reads,
        counts.deck_cards,
        deck.issued,
        deck.owned,
        if deck.issued > deck.count { "; one read takes 30" } else { "" }
    );
    t.answer(list)
}
