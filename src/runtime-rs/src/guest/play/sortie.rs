//! The card that each sortie of the original draws. The draw is a local one: it is stored before the game gets it, and the Master
//! has the card only when the game took it. Until then every sortie is answered with the same draw.
use super::{Turn, image, number, say, summon};
use crate::{
    local_master::Master,
    local_sortie::{self, MAX_CARDS, Outcome},
};
use std::cell::Cell;

/// The settings of the lotteries that the title server would have sent; the sortie needs an open one of type 3.
const BANK: u64 = image(0x1f1_8a10);
const BANK_TABLE: u64 = image(0x14f_33e8);
const SETTINGS: &str = concat!(
    r#"[{"tc_lottery_type":3,"lineup_id":1,"disp_priority":0,"frontispiece_id":0,"#,
    r#""start_time":"2018-01-01T07:00:00+09:00","end_time":"2099-12-31T23:59:59+09:00","summon_ticket_banner_id":0}]"#
);

#[derive(Default)]
pub(super) struct Lottery {
    done: Cell<bool>,
    loading: Cell<bool>,
}
/// Before the game first reads the settings: its own loader of a stored copy runs, and gets the text above.
pub(super) fn load_lottery(t: Turn) {
    let lottery = &t.play.lottery;
    if !t.play.choices.sortie_draw || lottery.done.replace(true) {
        return;
    }
    let table = t.get64(BANK);
    if table != BANK_TABLE {
        return say!(
            t,
            "portable.sortie_lottery bank object {:x} has vtable {:x}, not BankTloSetting: nothing loaded",
            super::in_image(BANK),
            super::in_image(table) as u32
        );
    }
    let (server, cache) = (t.get8(BANK + 0x80), t.get8(BANK + 0xa0));
    if server != 0 || cache != 0 {
        return say!(t, "portable.sortie_lottery TloSetting already holds data (server {server} cache {cache}): the original's own list is used");
    }
    lottery.loading.set(true);
    t.call(0xe0_f770, &[BANK]);
    lottery.loading.set(false);
    let (first, end) = (t.get64(BANK + 0xa8), t.get64(BANK + 0xb0));
    let count = if first != 0 && end >= first { (end - first) / 0x68 } else { 0 };
    let of_first = |at: u64| if count != 0 { t.get32(first + at) as i32 } else { -1 };
    say!(
        t,
        "portable.sortie_lottery TloSetting loaded by the image's own cache loader 0xe0f770 from the PC-native text: cache flag {}, {count} lottery setting(s){} type {} lineup {}; pass={}",
        t.get8(BANK + 0xa0),
        if count != 0 { "," } else { "" },
        of_first(0),
        of_first(4),
        t.pass()
    );
}
/// The loader asks for the stored text.
pub(super) fn lottery_text(t: Turn) -> bool {
    if !t.play.choices.sortie_draw || !t.play.lottery.loading.get() || !t.called_by(0xe1_ba50, 0xbe) {
        return false;
    }
    let to = t.this();
    t.with_room(0, |text| {
        t.write(text, SETTINGS.as_bytes());
        t.call(0x16_a5e0, &[to, text, SETTINGS.len() as u64]);
    });
    t.answer(1)
}

/// The cards of the sortie's answer. False: there is none.
pub(super) fn answer(t: Turn, manager: u64) -> bool {
    let play = t.play;
    let pass = t.pass();
    play.offered.take();
    if !play.choices.sortie_draw {
        say!(t, "portable.sortie_draw.refused FGO_PORTABLE_SORTIE_DRAW=off: single_battle_start not answered; pass={pass}");
        return false;
    }
    let adapter = summon::adapter(t);
    /* the request: 16 bytes for each card, the last four the lottery's number */
    let (request, end) = (t.get64(manager + 0xd8), t.get64(manager + 0xe0));
    let entries = if request != 0 && end >= request { (end - request) / 16 } else { 0 };
    let (state, count) = if adapter != 0 { (t.get8(adapter + 0xc), t.get32(adapter + 0x100)) } else { (0, 0) };
    let quest = t.get32(manager + 0xf0);
    let lineup = if entries != 0 { t.get32(request + 0xc) } else { 0 };
    if state != summon::PREPARED || !(1..=MAX_CARDS).contains(&(count as usize)) || u64::from(count) != entries {
        say!(
            t,
            "portable.sortie_draw.refused adapter not prepared for this request (state={state} count={count} request entries={entries}): no answer; pass={pass}"
        );
        return false;
    }
    let Some(storage) = play.storage() else {
        say!(t, "portable.sortie_draw.refused no local Master storage bound; pass={pass}");
        return false;
    };
    let (cards, outcome) = match local_sortie::begin(storage, play.seed(), quest, lineup, count as usize) {
        Ok(drawn) => drawn,
        Err(e) => {
            say!(
                t,
                "portable.sortie_draw.refused native draw status {} (no registered Master, damaged or foreign record, or no room): no answer; pass={pass}",
                e as u32
            );
            return false;
        }
    };
    let master = Master::load(storage).ok();
    t.with_room(0, |room| {
        t.set64(manager + 0x1e8, t.get64(manager + 0x1e0)); /* the answer's list: empty */
        for (i, &card) in (0..).zip(&cards) {
            summon::element(t, room, summon::stamp(t, adapter, i), card);
            let same = t.bytes::<12>(room) == t.bytes(request + 16 * i);
            let (new, new_servant) = master.as_ref().map_or((false, false), |m| local_sortie::novelty(m, card));
            t.set32(room + 0x14, new.into());
            t.set32(room + 0x18, new_servant.into());
            t.call(0x8c_c870, &[manager + 0x1e0, room]);
            say!(
                t,
                "portable.sortie_draw.card {}/{count}: tc_id {} dcrt_id {} is_new {} is_new_unq_id {} (stamp {} the request's)",
                i + 1,
                card.word0,
                card.word1,
                i32::from(new),
                i32::from(new_servant),
                if same { "equals" } else { "DIFFERS from" }
            );
        }
    });
    play.offered.replace(Some(cards));
    say!(
        t,
        "portable.sortie_draw.answer single_battle_start quest {quest} lineup {lineup}: {count} card(s), PC-native offline draw (not the arcade lottery), {}; pass={pass}",
        if outcome == Outcome::Resumed { "the stored pending draw (no reroll)" } else { "a new draw stored pending before the answer" }
    );
    true
}

/// The game's handlers have run: the Master gets the cards if the game has exactly these.
pub(super) fn accept(t: Turn) {
    let play = t.play;
    let Some(cards) = play.offered.take() else { return };
    let pass = t.pass();
    let adapter = summon::adapter(t);
    let result = t.call(0xae_9120, &[]);
    let state = if adapter != 0 { t.get8(adapter + 0xc) } else { 0 };
    let status = if result != 0 { t.get32(result) } else { 0 };
    if state != summon::ACCEPTED || status != 2 {
        return say!(
            t,
            "portable.sortie_draw.not_accepted adapter state 0x{state:x} result status {status}: nothing granted, the draw stays pending (same card next sortie); pass={pass}"
        );
    }
    for (i, offered) in (0..).zip(&cards) {
        let kept = summon::kept(t, adapter, i);
        if kept != *offered {
            return say!(
                t,
                "portable.sortie_draw.not_accepted record {i} holds {}/{}, offered {}/{}: nothing granted, the draw stays pending; pass={pass}",
                kept.word0,
                kept.word1,
                offered.word0,
                offered.word1
            );
        }
    }
    let Some(storage) = play.stored() else { return };
    let (status, outcome) = local_sortie::commit(storage, play.seed(), &cards);
    let master = Master::load(storage);
    say!(
        t,
        "portable.sortie_draw.commit adapter done (0x14), result status 2: commit status {} outcome {}; Master now {} card(s) (reload {}); pass={pass}",
        number(&status),
        match outcome {
            Outcome::Granted => "GRANTED",
            Outcome::Already => "ALREADY (interrupted commit, no second copy)",
            _ => "REFUSED (the draw stays pending)",
        },
        master.as_ref().map_or(0, |m| m.card_count),
        number(&master)
    );
}
