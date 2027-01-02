//! The Present Box: what is in it, to take presents out of it, and to remove them. Which presents a player gets is in
//! `local_present.rs`; what is taken goes where the game counts it.
use super::{PLAYER, Play, Turn, growth, number, say, shop};
use crate::{
    local_present::{self, Fate, Fates, Present, SUPPLY},
    local_quest,
};
use std::time::{SystemTime, UNIX_EPOCH};

/// How many presents wait: the number on the box.
const WAITING: u64 = PLAYER + 0x460;
/// In a list's answer: its lists, how many of them are shown, and how many past ones there can be.
const UNUSED: u64 = 0x08;
const USED: u64 = 0x20;
const REMOVED: u64 = 0x78;
const LIMITS: [u64; 5] = [0x68, 0x6c, 0x70, 0x90, 0x94];
const MOST_SHOWN: u32 = 100;
/// In a request: the numbers of the presents.
const NUMBERS: u64 = 0x80;

/// The quests won at least once: -1 is never, and a win can be 0.
fn cleared(play: &Play) -> usize {
    let records = play.stored().and_then(|storage| local_quest::load(storage).ok()).unwrap_or_default();
    records.iter().filter(|r| r.best_result >= 0).count()
}
fn all(play: &Play) -> Vec<Present> {
    local_present::presents(cleared(play), shop::goods(play))
}
/// What has become of them; none at all is given when that cannot be read.
fn fates(play: &Play) -> Option<Fates> {
    local_present::load(play.stored()?).ok()
}
/// The number on the box is told to the game, which has it from its server otherwise.
pub(super) fn count(play: &Play, m: super::super::eh::machine::Memory) {
    let waiting = fates(play).map_or(0, |fates| all(play).iter().filter(|p| !fates.contains_key(&p.id)).count());
    m.set(WAITING, waiting as u32);
}
/// The answer that lists the box.
pub(super) fn list(t: Turn, answer: u64) {
    let (presents, Some(fates)) = (all(t.play), fates(t.play)) else { return };
    let waiting = presents.iter().rev().filter(|p| !fates.contains_key(&p.id)).take(MOST_SHOWN as usize);
    let waiting = local_present::list_json(waiting);
    shop::read_list(t, 0xe8_2f00, answer + UNUSED, &waiting);
    for (at, reader, fate) in [(USED, 0xe8_3290, Fate::Taken), (REMOVED, 0xe7_b540, Fate::Removed)] {
        shop::read_list(t, reader, answer + at, &local_present::past_json(&presents, &fates, fate));
    }
    LIMITS.iter().for_each(|at| t.set32(answer + at, MOST_SHOWN));
    say!(t, "portable.present.list {} present(s), {} of them taken or removed; pass={}", presents.len(), fates.len(), t.pass());
}

/// The presents that a request names.
pub(super) struct Order {
    presents: Vec<Present>,
    fate: Fate,
}
pub(super) fn order(t: Turn, manager: u64, fate: Fate) -> Option<Order> {
    let (first, end) = (t.get64(manager + NUMBERS), t.get64(manager + NUMBERS + 8));
    if end < first || (end - first) / 4 > u64::from(MOST_SHOWN) {
        return None;
    }
    let (wanted, fates) = ((first..end).step_by(4).map(|at| t.get32(at)).collect::<Vec<_>>(), fates(t.play)?);
    let presents: Vec<_> = all(t.play).into_iter().filter(|p| wanted.contains(&p.id.into()) && !fates.contains_key(&p.id)).collect();
    say!(t, "portable.present.request {fate:?} {wanted:?}: {} of them are there; pass={}", presents.len(), t.pass());
    (!presents.is_empty()).then_some(Order { presents, fate })
}
impl Order {
    /// Noted first, so that nothing can be taken twice.
    pub fn carry_out(&self, t: Turn) {
        let (Some(storage), Some(mut fates)) = (t.play.storage(), fates(t.play)) else { return };
        if self.fate == Fate::Taken && !growth::can_store_after_present(t.play, t.m.memory) {
            say!(t, "portable.present.refused cannot persist growth before taking {} present(s): left waiting; pass={}", self.presents.len(), t.pass());
            return;
        }
        let now = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |time| time.as_secs() as u32);
        fates.extend(self.presents.iter().map(|p| (p.id, (self.fate, now))));
        let stored = local_present::put(storage, &fates);
        let mut growth_saved = true;
        if stored.is_ok() && self.fate == Fate::Taken {
            for p in &self.presents {
                if p.kind == SUPPLY {
                    growth::earn_qp(t.m.memory, p.amount);
                } else {
                    growth::earn(t, shop::bag(p.kind), p.item, p.amount as i32);
                }
            }
            growth_saved = growth::store_after_present(t.play, t.m.memory);
            if !growth_saved {
                say!(t, "portable.present.warning failed to persist growth after taking {} present(s); pass={}", self.presents.len(), t.pass());
            }
        }
        count(t.play, t.m.memory);
        say!(t, "portable.present.done {:?} {} present(s), store status {}, growth_saved={growth_saved}; pass={}", self.fate, self.presents.len(), number(&stored), t.pass());
    }
}
