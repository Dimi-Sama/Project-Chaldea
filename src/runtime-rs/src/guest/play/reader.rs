//! The card reader: a virtual one, with the selected Master on it. The game has an empty adapter where the cabinet's reader would
//! be, and a unit without functions behind it; only these two objects are answered for, with the unit's own list of functions.
use super::{Play, Turn, image, say};
use crate::local_profile::{CardRecord, Reader};
use std::ffi::c_uint;

/// `fgo_play_reader_counts`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Counts {
    calls: u64,
    starts: u64,
    cards: u64,
    cancels: u64,
    facade_calls: u64,
    source_queries: u64,
    source_available: u64,
    bound: u32,
    first_start: u32,
    first_card: u32,
    last_slot: u32,
    local_id: u32,
    unused: c_uint,
}
fn count(play: &Play, change: impl FnOnce(&mut Counts)) -> Counts {
    let mut counts = play.reader.get();
    change(&mut counts);
    play.reader.set(counts);
    counts
}

const MANAGER: u64 = image(0x1bf_90a0);
const ADAPTER_TABLE: u64 = image(0x130_3fc0);
const UNIT: u64 = image(0x197_cac8);
const UNIT_TABLE: u64 = image(0x130_0f88);

/// The record of a card, as the game's own function makes an empty one, with the local number and its code.
fn write_card(t: Turn, at: u64, card: &CardRecord) {
    t.clear(at, 0x60);
    t.set8(at, card.valid);
    t.set8(at + 1, card.mobile);
    t.write(at + 2, &card.offline_id);
    t.write(at + 0x13, &card.access_code);
    t.set32(at + 0x20, card.aime_id);
    t.set8(at + 0x24, card.sega_id_registered);
    t.set64(at + 0x40, 15); /* the room of an empty std::string */
}

pub(super) fn ask(t: Turn, reader: &mut Reader, function: u32) -> bool {
    // SAFETY: the promise of `fgo_play_create`.
    let now = unsafe { (t.play.host.now)() };
    if function == 0x88_95e0 {
        reader.update(now);
        return source(t);
    }
    let this = t.this();
    if this == 0 {
        return false;
    }
    let manager = t.get64(MANAGER);
    let adapter = if manager != 0 { t.get64(manager + 0x100) } else { 0 };
    let answer = if adapter != 0 && this == adapter && t.get64(adapter) == ADAPTER_TABLE {
        if function != 0x23_b700 {
            return false;
        }
        count(t.play, |c| c.facade_calls += 1);
        1 /* there is a reader */
    } else if this == UNIT && t.get64(UNIT) == UNIT_TABLE {
        count(t.play, |c| (c.calls, c.last_slot) = (c.calls + 1, function));
        match function {
            /* active, ready, connected, busy */
            0x23_b1e0 | 0x23_b1f0 | 0x23_b210 | 0x23_b200 => {
                reader.update(now);
                (function != 0x23_b200 || reader.is_busy()).into()
            }
            /* an error, which, its detail; something to confirm, of what kind, the answer to it */
            0x23_b220 | 0x23_b230 | 0x23_b240 | 0x23_b270 | 0x23_b280 | 0x23_b370 => {
                reader.update(now);
                0
            }
            0x23_b250 => start(t, reader, now),
            0x23_b390 => match t.m.general(super::super::eh::machine::RDX) {
                0 => return false,
                to => {
                    reader.update(now);
                    give(t, &reader.card(), to)
                }
            },
            0x23_b3f0 => {
                let cancelled = reader.cancel(now);
                count(t.play, |c| c.cancels += u64::from(cancelled));
                cancelled.into()
            }
            _ => return false,
        }
    } else {
        return false;
    };
    count(t.play, |c| c.bound = 1);
    t.answer(answer)
}
fn start(t: Turn, reader: &mut Reader, now: u64) -> u64 {
    let started = reader.start(now);
    if started {
        let pass = t.pass();
        let first = t.play.reader.get().first_start == 0;
        count(t.play, |c| {
            c.starts += 1;
            if first {
                c.first_start = pass;
            }
        });
        if first {
            say!(t, "portable.profile.reader.start pass={pass} ret={:x}", t.caller());
        }
    }
    started.into()
}
fn give(t: Turn, card: &CardRecord, to: u64) -> u64 {
    write_card(t, to, card);
    let number = card.aime_id;
    if number != u32::MAX {
        let counts = count(t.play, |c| c.cards += 1);
        if counts.first_card == 0 {
            let pass = t.pass();
            count(t.play, |c| (c.first_card, c.local_id) = (pass, number));
            say!(t, "portable.profile.reader.card pass={pass} local-profile={number:08x} (local namespace; not an Aime credential)");
        }
    }
    to
}
/// Whether a card can be read now. The original also asks whether the cabinet is logged in to its network, which does not
/// exist here: nothing is said about that.
fn source(t: Turn) -> bool {
    let counts = count(t.play, |c| (c.source_queries, c.source_available) = (c.source_queries + 1, c.source_available + 1));
    if counts.source_queries == 1 {
        say!(t, "portable.profile.card_source first query pass={} ret={:x}: local reader ready; Allnet facade not consulted", t.pass(), t.caller());
    }
    t.answer(1)
}
