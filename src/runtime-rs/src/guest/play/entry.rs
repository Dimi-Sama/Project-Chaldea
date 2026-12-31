//! A player comes in: who they are, what the game does next, and that nothing is to be paid.
use super::{Turn, number, say};
use crate::{
    local_master::{Master, REGISTERED},
    local_play,
};

/// The login's status for a card without a player, and for one with.
const NO_PLAYER: i32 = -3;
const PLAYER: i32 = 1;

/// The login asks a server which player a card belongs to. Its answer is a status and a small record in the login's manager; the
/// game's own handler does the rest. A registered Master is a player that exists, with what the Master really has.
pub(super) fn ask(t: Turn) -> bool {
    let this = t.this();
    if this == 0 || t.get64(this) != super::image(0x140_4e90) {
        return false;
    }
    let play = t.play;
    let first = play.counts.get().entries == 0;
    let master = play.stored().and_then(|s| Master::load(s).ok()).filter(|m| m.registration == REGISTERED && m.card_count > 0);
    play.returning.set(master.is_some());
    if master.is_some() {
        super::summon::issue_first(play);
    }
    let status = if let Some(master) = master { welcome(t, this, &master, first) } else { NO_PLAYER };
    t.set32(this + 0xb8, status as u32);
    // SAFETY: the promise of `fgo_play_create`.
    if unsafe { (play.host.call_raising)(t.m.cpu(), 0xb1_05b0, this) } != 0 {
        return true;
    }
    let pass = t.pass();
    play.count(|c| c.entries = c.entries.wrapping_add(1));
    if first || status == PLAYER {
        play.count(|c| (c.entry_status, c.entry_pass) = (status as u32, pass));
        let who = if status == PLAYER { "returning player: registered local Master" } else { "no player" };
        say!(t, "portable.local_entry pre_start answered from the local profile: status {status} ({who}), no network; pass={pass}");
    }
    t.answer(1)
}
fn welcome(t: Turn, this: u64, master: &Master, first: bool) -> i32 {
    let name = master.name();
    if first {
        say!(
            t,
            "portable.master.reload owned codec: name={} gender={} registered={} card_count={} first_words={}/{} (card use by game unverified)",
            String::from_utf8_lossy(name),
            master.gender,
            master.registration,
            master.card_count,
            master.cards[0].word0,
            master.cards[0].word1
        );
    }
    t.with_room(0, |text| {
        t.write(text, name);
        t.set8(text + name.len() as u64, 0);
        t.call(0x07_0fe0, &[this + 0xc0, text]);
    });
    t.set32(this + 0xe0, master.gender.into());
    t.set32(this + 0x140, 1); /* agreed to the terms, before they gave their name */
    let experience = t.play.stored().map_or(Err(crate::Status::Unavailable), |s| local_play::load(s));
    if let Ok(experience) = experience {
        t.set32(this + 0xe4, experience);
    }
    say!(t, "portable.play_data.load master exp {} into the login answer (store status {})", experience.unwrap_or(0), number(&experience));
    PLAYER
}

/// The step of the card screen after the login. In the program file its cases lie apart from the function, which was therefore
/// translated without most of them: they are written out here.
pub(super) fn login_step(t: Turn) -> bool {
    let this = t.this();
    if this == 0 {
        return false;
    }
    let state = t.get32(this + 0x80);
    if !t.asks(0x18_2c60, &[this + 0xb0]) {
        return t.answer(state.into());
    }
    let screen = t.call(0x88_1c80, &[]);
    t.set32(screen + 0x80, 0x1e);
    t.call(0xd3_37a0, &[super::image(0x13a_bb50), 0]);
    let slot = t.m.stack() + 0x10;
    t.set64(slot, 0);
    t.call(0xaf_dbb0, &[this + 0xff, slot]);
    let result = t.get32(slot);
    let outcome = |value: u32| t.set32(this + 0xb8, value);
    let flag = |at: u64| t.get8(this + at) != 0;
    let refuse = || {
        t.call(0x88_9a90, &[this, 1]);
        0x25
    };
    let agreed = |player: u64| t.asks(0xb8_7e60, &[player]);
    /* the terms first, and then that state */
    let terms_then = |state: u32| {
        t.set32(this + 0x104, state);
        0x1f
    };
    let next = match result {
        0 | 1 | 3 | 4 | 5 => {
            outcome(2);
            t.call(0x88_b740, &[]);
            refuse()
        }
        2 => {
            outcome(2);
            t.call(0x88_b740, &[]);
            if flag(0xfe) { 0x16 } else { refuse() }
        }
        6 => {
            outcome(if flag(0xfe) { 7 } else { 4 });
            let player = t.call(0xb8_78c0, &[]);
            if !agreed(player) || flag(0x108) { 0x26 } else { terms_then(0x26) }
        }
        7 => {
            outcome(if flag(0xfe) { 8 } else { 3 });
            if flag(0xfd) {
                t.call(0x88_99a0, &[this]);
                0x26
            } else {
                let player = t.call(0xb8_78c0, &[]);
                let state = if t.asks(0x18_8980, &[]) { 9 } else { 0xb };
                if agreed(player) {
                    terms_then(state)
                } else {
                    t.call(0x88_99a0, &[this]);
                    state
                }
            }
        }
        8 => {
            t.call(0x88_b740, &[]);
            let player = t.call(0xb8_78c0, &[]);
            if agreed(player) { terms_then(0x21) } else { 0x21 }
        }
        _ => state,
    };
    say!(t, "portable.card_login_step pre_start result={result} -> controller result={} next state={next} pass={}", t.get32(this + 0xb8), t.pass());
    t.answer(next.into())
}

/// The registration of a new player begins; its argument says whether the credits were paid, and without them it would sell
/// some first. Nothing is sold here.
pub(super) fn pay(t: Turn) {
    if t.this() & 0xff != 0 {
        return;
    }
    t.m.set_general(super::RCX, 1);
    t.play.count(|c| c.free_play = c.free_play.wrapping_add(1));
    if t.play.counts.get().free_play == 1 {
        say!(t, "portable.free_play CARD_ENTRY_MAIN started as already paid (no BUY_GP window); pass={}", t.pass());
    }
}
