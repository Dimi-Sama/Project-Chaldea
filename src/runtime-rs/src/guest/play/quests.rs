//! The title server's part of a quest: which results the player has, the start of a sortie, its result. The game's own functions
//! ask and take the answers; what they computed for a battle is what is stored, and what they get back later.
use super::{
    IMAGE, PLAYER, Play, Turn,
    enhance::{self, REQUESTS, Way},
    growth, image, number, present, say, shop, sortie,
};
use crate::{
    local_chapter, local_play,
    local_present::Fate,
    local_quest::{self, Record},
};
use std::cell::Cell;

/// A request that is answered: the manager's table of functions, its functions that ask and that look for the answer, where it
/// notes that it has asked, and where its answer begins.
pub(super) struct Title {
    table: u64,
    ask: u32,
    look: u32,
    sent: u64,
    answer: u64,
    name: &'static str,
    kind: Kind,
    /// Asked, not answered yet.
    asked: Cell<bool>,
    /// The original runs, called from here.
    inside: Cell<bool>,
    answers: Cell<u32>,
}
#[derive(Clone, Copy, PartialEq)]
enum Kind {
    /// The results of a singularity.
    Progress,
    Points,
    BattleStart,
    BattleResult,
    Enhance(Way),
    /// What the player may still buy in a shop.
    Shop,
    Buy,
    Presents,
    /// Presents are taken, or removed.
    Present(Fate),
    Costume,
    /// The chapters up to one are skipped.
    Skip,
}
/// What the player wants done, when it can be.
enum Order {
    Enhance(enhance::Order),
    Buy(shop::Order),
    Present(present::Order),
    Costume(shop::Unlock),
}
impl Title {
    const fn new(name: &'static str, kind: Kind, table: u64, [ask, look]: [u32; 2], sent: u64, answer: u64) -> Self {
        Self { table: image(table), ask, look, sent, answer, name, kind, asked: Cell::new(false), inside: Cell::new(false), answers: Cell::new(0) }
    }
}
pub(super) const TITLES: usize = 15;
pub(super) const fn titles() -> [Title; TITLES] {
    const fn enhance(i: usize) -> Title {
        let (name, way, table, functions, sent, answer) = REQUESTS[i];
        Title::new(name, Kind::Enhance(way), table, functions, sent, answer)
    }
    [
        Title::new("get_singularity_quest_progress", Kind::Progress, 0x140_5b50, [0xaf_f510, 0xaf_5820], 0x88, 0x160),
        Title::new("get_summon_point", Kind::Points, 0x140_75f0, [0xaf_f840, 0xaf_5a80], 0x88, 0xa0),
        Title::new("single_battle_start", Kind::BattleStart, 0x140_5790, [0xb0_0180, 0xaf_6380], 0xc4, 0x1d8),
        Title::new("single_battle_result", Kind::BattleResult, 0x140_5910, [0xb0_31c0, 0xaf_85b0], 0x16c, 0x250),
        enhance(0),
        enhance(1),
        enhance(2),
        enhance(3),
        Title::new("get_shop_product_list", Kind::Shop, 0x140_67b0, [0xb0_2340, 0xaf_7b20], 0xb4, 0x1a0),
        Title::new("buy_shop_product", Kind::Buy, 0x140_6870, [0xb0_0bc0, 0xaf_6aa0], 0xbc, 0x1b0),
        Title::new("get_present_box", Kind::Presents, 0x140_62d0, [0xb0_1f10, 0xaf_7790], 0x90, 0x158),
        Title::new("use_present", Kind::Present(Fate::Taken), 0x140_6390, [0xb0_4690, 0xaf_9390], 0x9c, 0x170),
        Title::new("remove_present", Kind::Present(Fate::Removed), 0x140_6c30, [0xb0_2fb0, 0xaf_8480], 0x9c, 0x170),
        Title::new("unlock_spiritual_costume", Kind::Costume, 0x140_6ab0, [0xb0_44c0, 0xaf_9260], 0x88, 0x150),
        Title::new("skip_singularity", Kind::Skip, 0x140_7470, [0xb0_3350, 0xaf_86e0], 0x88, 0x148),
    ]
}
/// What the progress' handler makes of its answer: a status and a code.
const PROGRESS: u64 = image(0x1c8_cb68);
/// Where the player has their experience and their QP.
const EXPERIENCE: u64 = PLAYER + 0x80;
const MONEY: u64 = PLAYER + 0x3cc;
/// The last chapter that they have skipped. Every answer says it again.
pub(super) const LAST_SKIPPED: u64 = PLAYER + 0x1_b518;
/// A quest's result in an answer or a request.
const RESULT: u64 = 0xd0;
const MOST_RESULTS: u64 = 32;
const MOST_TEXT: usize = 0x60000;

pub(super) fn title(t: Turn, function: u32) -> bool {
    let manager = t.this();
    if manager == 0 || !t.play.registered() {
        return false;
    }
    let Some(title) = t.play.titles.iter().find(|title| title.ask == function || title.look == function) else { return false };
    if !(IMAGE..IMAGE + super::IMAGE_BYTES).contains(&manager) || t.get64(manager) != title.table {
        return false;
    }
    if !matches!(title.kind, Kind::Progress | Kind::Points | Kind::BattleStart | Kind::BattleResult | Kind::Skip) && !growth::is_kept(t) {
        return false;
    }
    if title.kind == Kind::Skip && !t.play.keeps_chapters() {
        return false;
    }
    if title.ask == function { ask(t, title, manager) } else { answer(t, title, manager) }
}
/// The original asks: it empties the answer, and finds no server. The request then counts as sent, so that the game looks for
/// the answer.
fn ask(t: Turn, title: &Title, manager: u64) -> bool {
    if title.inside.replace(true) {
        return false;
    }
    t.call(title.ask.into(), &[manager]);
    title.inside.set(false);
    let sent = t.get8(manager + title.sent);
    t.set8(manager + title.sent, 1);
    title.asked.set(true);
    let pass = t.pass();
    if title.kind == Kind::Progress {
        let singularity = t.get32(manager + 0x9c) as i32;
        say!(
            t,
            "portable.quest_progress.start singularity {singularity} (request +0x9c), original start ran (its send reported {sent}); answer armed locally; pass={pass}"
        );
    } else {
        say!(t, "portable.local_title.start {}: original start ran (its send reported {sent}); answer armed locally; pass={pass}", title.name);
    }
    if title.kind == Kind::BattleStart {
        let word = |at: u64| t.get32(manager + at);
        say!(
            t,
            "portable.battle_start.request word +0xd4={}, quest {} (manager +0xa0 -> request +0xf0), request words +0x110={} +0x114={} +0x118={} +0x11c={} +0x120={}",
            word(0xd4),
            word(0xf0),
            word(0x110),
            word(0x114),
            word(0x118),
            word(0x11c),
            word(0x120)
        );
    }
    t.answer(1)
}
fn answer(t: Turn, title: &Title, manager: u64) -> bool {
    if !title.asked.get() {
        return false;
    }
    if title.kind == Kind::BattleStart && !sortie::answer(t, manager) {
        title.asked.set(false);
        return false; /* the original looks, and finds no answer */
    }
    title.asked.set(false);
    title.answers.set(title.answers.get().wrapping_add(1));
    let table = t.get64(manager);
    if title.kind == Kind::Progress {
        give_results(t, manager);
    }
    let order = match title.kind {
        Kind::Enhance(way) => enhance::order(t, way, manager).map(Order::Enhance),
        Kind::Buy => shop::order(t, manager).map(Order::Buy),
        Kind::Present(fate) => present::order(t, manager, fate).map(Order::Present),
        Kind::Costume => shop::unlock(t, manager).map(Order::Costume),
        _ => None,
    };
    let skipped = (title.kind == Kind::Skip).then(|| skip(t, manager)).flatten();
    let refused = match title.kind {
        Kind::Enhance(_) | Kind::Buy | Kind::Present(_) | Kind::Costume => order.is_none(),
        Kind::Skip => skipped.is_none(),
        _ => false,
    };
    t.set32(manager + title.answer, if refused { 2 } else { 1 }); /* success */
    match (&order, title.kind) {
        (Some(Order::Enhance(order)), _) => order.say(t, manager + title.answer),
        (Some(Order::Buy(order)), _) => shop::fill(t, manager + title.answer, t.get32(manager + 0x80), Some(order)),
        (None, Kind::Shop | Kind::Buy) => shop::fill(t, manager + title.answer, t.get32(manager + 0x80), None),
        (_, Kind::Presents) => present::list(t, manager + title.answer),
        /* nothing that would make the game print or show a card */
        (_, Kind::Present(Fate::Taken)) => [4, 8].iter().for_each(|at| t.set32(manager + title.answer + at, u32::MAX)),
        _ => {}
    }
    let player = || (t.get32(EXPERIENCE), t.get32(MONEY));
    let before = player();
    let last_skipped = skipped.unwrap_or_else(|| t.get32(LAST_SKIPPED));
    growth::through(t, || {
        t.call(t.get64(table + 0x48).wrapping_sub(IMAGE), &[manager]);
    });
    if t.play.keeps_chapters() {
        t.set32(LAST_SKIPPED, last_skipped);
    }
    let after = player();
    if after != before && title.answers.get() < 64 {
        say!(
            t,
            "portable.player_record {} answer handler: master exp {} -> {}, qp {} -> {} (read only)",
            title.name,
            before.0,
            after.0,
            before.1,
            after.1
        );
    }
    if let Some(order) = &order {
        match order {
            Order::Enhance(order) => order.carry_out(t),
            Order::Buy(order) => order.carry_out(t),
            Order::Present(order) => order.carry_out(t),
            Order::Costume(unlock) => unlock.carry_out(t),
        }
        growth::store(t.play, t.m.memory);
    }
    t.set32(PLAYER + 8, 0); /* as the original does once it has its answer */
    t.call(t.get64(table + 0x50).wrapping_sub(IMAGE), &[manager]);
    match title.kind {
        Kind::BattleStart => sortie::accept(t),
        Kind::BattleResult => {
            store_results(t);
            growth::store(t.play, t.m.memory);
        }
        _ => {}
    }
    let pass = t.pass();
    let cmd_result = if refused { 2 } else { 1 };
    if title.kind == Kind::Progress {
        let results = t.get64(manager + 0x170).wrapping_sub(t.get64(manager + 0x168)) / RESULT;
        say!(
            t,
            "portable.quest_progress.answer local: cmd_result {cmd_result}, {results} quest result(s), no co-op record; result block status={} code={}; pass={pass}",
            t.get32(PROGRESS),
            t.get32(PROGRESS + 4)
        );
        t.play.quests_logged_at.set(pass.wrapping_add(3));
    } else {
        say!(t, "portable.local_title.answer {}: cmd_result {cmd_result} over the answer the original start reset (no list entry); pass={pass}", title.name);
    }
    t.answer(1)
}

/// The player skips the chapters up to one: it is stored, and said in the answer. The game then opens what follows.
fn skip(t: Turn, manager: u64) -> Option<u32> {
    let singularity = t.get32(manager + 0x9c);
    let stored = t.play.storage().ok_or(crate::Status::Unavailable).and_then(|storage| local_chapter::skip(storage, singularity as i32));
    say!(t, "portable.chapters skip up to {singularity}: store status {}", number(&stored));
    stored.ok()?;
    t.set32(manager + 0x3e8, singularity);
    Some(singularity)
}

/// The stored results of the singularity that is asked for, through the game's own reader of a server's.
fn give_results(t: Turn, manager: u64) {
    let Some(storage) = t.play.stored() else { return };
    let records = match local_quest::load(storage) {
        Ok(records) => records,
        Err(e) => return say!(t, "portable.quest_progress.store unreadable (status {}): answered without results", e as u32),
    };
    let singularity = t.get32(manager + 0x9c) as i32;
    let records: Vec<_> = records.into_iter().filter(|r| r.singularity_id == singularity).collect();
    if records.is_empty() {
        return;
    }
    let text = local_quest::json(&records);
    if text.len() > MOST_TEXT {
        return say!(t, "portable.quest_progress.store text of {} byte(s) does not fit the scratch area: answered without results", text.len());
    }
    let list = manager + 0x168;
    t.with_room(text.len() as u64 + 0x40, |room| {
        let (json, read, copy) = (room, room + 0x10, room + 0x30);
        t.clear(room, 0x30);
        t.write(copy, text.as_bytes());
        t.call(0x16_a5e0, &[json, copy, text.len() as u64]);
        t.call(0xe7_aa50, &[read, json]);
        t.call(0x57_1070, &[list]); /* the list that was there */
        for at in [0, 8, 16] {
            t.set64(list + at, t.get64(read + at));
            t.set64(read + at, 0);
        }
        t.call(0x12_16a0, &[json]);
    });
    let given = (t.get64(list + 8).wrapping_sub(t.get64(list)) / RESULT) as u32;
    say!(
        t,
        "portable.quest_progress.store singularity {singularity}: {} stored quest result(s) answered through the image's reader 0xe7aa50 ({given} element(s) in the answer)",
        records.len()
    );
}

fn result_range_len(first: u64, end: u64) -> Option<usize> {
    if first == 0 && end == 0 {
        return Some(0);
    }
    if first == 0 || end < first || (end - first) % RESULT != 0 {
        return None;
    }
    let count = (end - first) / RESULT;
    (count <= MOST_RESULTS).then_some(count as usize)
}

/// The game hands over the result of a battle, to be sent: the quests' results in it are copied.
pub(super) fn capture(t: Turn) {
    if !t.called_by(0xb1_3cc0, 0x178) {
        return;
    }
    let play = t.play;
    let pass = t.pass();
    let container = t.m.general(super::super::eh::machine::RDX);
    let (first, end) = (t.get64(container + 0x200), t.get64(container + 0x208));
    play.results.take();
    let Some(count) = result_range_len(first, end) else {
        return say!(t, "portable.battle_result.capture quest_progress_list not readable ({first:x}..{end:x}): nothing captured; pass={pass}");
    };
    let records: Vec<_> = (0..count).map(|i| read_result(t, first + i as u64 * RESULT)).collect();
    for (i, r) in (1..).zip(&records) {
        say!(
            t,
            "portable.battle_result.capture client quest progress {i}/{count}: singularity {} quest {} is_opened {} best_result {} mission_all_clear {} now_mission {} qp {} first_clear_reward {} clear_for_mission {} clear_time {} result_rank {} best_clear_time {} best_rank {}",
            r.singularity_id,
            r.quest_id,
            r.is_opened,
            r.best_result,
            r.is_mission_all_clear,
            r.now_mission_no,
            r.is_qp_appear,
            r.is_get_first_clear_reward,
            r.quest_clear_for_mission,
            r.clear_time,
            r.result_rank,
            r.best_clear_time,
            r.best_result_rank
        );
    }
    let (first, end) = (t.get64(container + 0x1e8), t.get64(container + 0x1f0));
    let bytes = if first != 0 && end >= first { end - first } else { 0 };
    say!(
        t,
        "portable.battle_result.capture container {container:x}: {count} quest progress element(s), singularity_progress_list {bytes} byte(s); pass={pass}"
    );
    play.results.replace(Some(records));
}
fn read_result(t: Turn, at: u64) -> Record {
    let flag = |offset: u64| u8::from(t.get8(at + offset) != 0);
    let half = |offset: u64| i16::from_le_bytes(t.bytes(at + offset));
    let word = |offset: u64| t.get32(at + offset) as i32;
    Record {
        singularity_id: word(0x60),
        quest_id: word(0x64) as u32,
        is_opened: flag(0x68),
        is_mission_all_clear: flag(0x6c),
        is_qp_appear: flag(0x98),
        is_get_first_clear_reward: flag(0x99),
        best_result: half(0x6a),
        now_mission_no: half(0x6e),
        quest_clear_for_mission: word(0xb8),
        clear_time: word(0xbc),
        result_rank: word(0xc0),
        best_clear_time: word(0xc4),
        best_result_rank: word(0xc8),
    }
}
/// The game has taken the answer to its battle: if well, the player's experience and the copied results are stored.
fn store_results(t: Turn) {
    let play = t.play;
    let pass = t.pass();
    let result = t.call(0xae_9f50, &[]);
    let status = if result != 0 { t.get32(result) } else { 0 };
    let Some(records) = play.results.take() else {
        return say!(t, "portable.battle_result.commit nothing captured from the client's request: no progress stored; pass={pass}");
    };
    if status != 2 {
        return say!(t, "portable.battle_result.commit result status {status} (not accepted): no progress stored; pass={pass}");
    }
    let storage = play.storage();
    if let Some(storage) = storage {
        let experience = t.get32(EXPERIENCE);
        let stored = local_play::put_master_exp(storage, experience);
        say!(
            t,
            "portable.play_data.commit master exp {experience} as the client computed it: store status {}, {}; pass={pass}",
            number(&stored),
            match stored {
                Err(_) => "not written",
                Ok(local_play::Outcome::Stored) => "stored",
                Ok(local_play::Outcome::Kept) => "lower than the stored value, kept the stored one",
                Ok(_) => "unchanged",
            }
        );
    }
    if records.is_empty() {
        return say!(t, "portable.battle_result.commit the client sent no quest progress: nothing to store; pass={pass}");
    }
    let Some(storage) = storage else {
        return say!(t, "portable.battle_result.commit no local storage bound; pass={pass}");
    };
    let stored = local_quest::put(storage, &records);
    let all = local_quest::load(storage);
    say!(
        t,
        "portable.battle_result.commit accepted (status 2): {} quest record(s) as the client computed them, store status {}; the store now holds {} quest(s) (reload {}); pass={pass}",
        records.len(),
        number(&stored),
        all.as_ref().map_or(0, Vec::len),
        number(&all)
    );
}

/// Logs the player's quests, once the game has looked at which are open.
pub(super) fn log_records(play: &Play, memory: super::super::eh::machine::Memory) {
    let (mut count, mut open, mut cleared, mut logged) = (0, 0, 0, 0);
    for record in (PLAYER + 0x7c0..).step_by(0x58).take(0x400) {
        let word = |at: u64| memory.get::<u32>(record + at);
        let byte = |at: u64| memory.get::<u8>(record + at);
        let quest = word(0x1c);
        if quest == 0 {
            break;
        }
        let (singularity, best) = (word(0x18) as i32, word(0x24) as i32);
        count += 1;
        open += u32::from(byte(0x52) != 0);
        cleared += u32::from(best != -1);
        if (byte(0x52) != 0 || singularity == 0) && logged < 12 {
            logged += 1;
            say!(
                play,
                "portable.quest_progress.record quest {quest} singularity {singularity}: is_opened={} best_result={best} mission_all_clear={} now_mission={} | conditions met={} new={} linked={} in answer={}",
                byte(0x20),
                byte(0x28),
                memory.get::<u16>(record + 0x2a),
                byte(0x52),
                byte(0x53),
                u32::from(memory.get::<u64>(record + 0x48) != 0),
                byte(0x55)
            );
        }
    }
    say!(
        play,
        "portable.quest_progress.records {count} quest record(s) in the player record: {open} with their conditions met, {cleared} with a result (best_result != -1); pass={}",
        play.pass()
    );
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn result_range_accepts_null_empty_and_rejects_bad_ranges() {
        assert_eq!(result_range_len(0, 0), Some(0));
        assert_eq!(result_range_len(0x1000, 0x1000), Some(0));
        assert_eq!(result_range_len(0x1000, 0x1000 + RESULT), Some(1));
        assert_eq!(result_range_len(0x1000, 0x1000 + RESULT * MOST_RESULTS), Some(MOST_RESULTS as usize));
        assert_eq!(result_range_len(0, RESULT), None);
        assert_eq!(result_range_len(0x2000, 0x1000), None);
        assert_eq!(result_range_len(0x1000, 0x1001), None);
        assert_eq!(result_range_len(0x1000, 0x1000 + RESULT * (MOST_RESULTS + 1)), None);
    }
}
