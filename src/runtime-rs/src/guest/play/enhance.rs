//! What a player does with their Servants: levels, skills, ascension, Holy Grails. The game asks its server for all of it, and
//! says in the request what it costs. The rules here are those of the game's own screens for when it runs without a server.
use super::{Turn, growth, say};
use crate::{local_growth::Servant, local_shop::GRAIL};
use std::time::{SystemTime, UNIX_EPOCH};

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Way {
    Level,
    Skill,
    Ascension,
    Grail,
}
/// What is paid: QP, and amounts by number from the player's bags (`growth.rs`).
#[derive(Default)]
struct Price {
    qp: u32,
    items: Vec<(usize, i32, i32)>,
}
pub(super) struct Order {
    way: Way,
    servant: Servant,
    price: Price,
    /// How good a level's enhancement was: 1 to 3, which is also how many times its experience is given.
    luck: u32,
}
const LIMIT: usize = 0;
const EXP: usize = 1;
const SKILLS: usize = 2;
const SKILL_STEPS: usize = 5;
const EXCEEDED: usize = 17;
const MOST_LIMIT: i32 = 4;
const MOST_SKILL: i32 = 10;
/// The player's bags. A Holy Grail is with the things for ascension.
const EXPERIENCE: usize = 0;
const COMMON: usize = 1;
const ASCENSION: usize = 2;
const SKILL: usize = 3;
const MOST_KINDS: u64 = 64;
/// In how many of 100 an enhancement is worth three times, or twice, its experience.
const TRIPLE: u32 = 1;
const DOUBLE: u32 = 10;

fn list(t: Turn, at: u64, bag: usize, items: &mut Vec<(usize, i32, i32)>) -> bool {
    let (first, end) = (t.get64(at), t.get64(at + 8));
    if end < first || (end - first) / 8 > MOST_KINDS {
        return false;
    }
    items.extend((first..end).step_by(8).map(|at| (bag, t.get32(at) as i32, t.get32(at + 4) as i32)));
    true
}
/// The level, its limit, and the experience at that limit, as the game counts them.
fn level(t: Turn, servant: &Servant) -> [i32; 3] {
    t.with_room(0x80, |room| {
        t.clear(room, 0x80);
        t.set32(room, servant.id.into());
        for (at, word) in [(4, LIMIT), (8, EXP), (12, EXCEEDED)] {
            t.set32(room + at, servant.words[word] as u32);
        }
        t.set8(room + 16, 1);
        t.call(0x64_8550, &[room + 0x40, room]);
        [0, 4, 0x14].map(|at| t.get32(room + 0x40 + at) as i32)
    })
}
fn luck(rate: u32) -> u32 {
    let now = SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |time| time.subsec_nanos() / 100 % 10_000);
    let rate = rate.clamp(100, 1000);
    if now < TRIPLE * rate {
        3
    } else if now < (TRIPLE + DOUBLE) * rate {
        2
    } else {
        1
    }
}
/// What the request of `manager` asks for. None when it cannot be done or paid: the game then says so.
pub(super) fn order(t: Turn, way: Way, manager: u64) -> Option<Order> {
    let word = |at: u64| t.get32(manager + at);
    let mut price = Price::default();
    let (id, read) = match way {
        Way::Level => {
            price.qp = word(0xb8);
            (word(0xb4), list(t, manager + 0xc0, EXPERIENCE, &mut price.items))
        }
        Way::Skill => {
            price.qp = word(0xd0);
            (word(0xc4), list(t, manager + 0xd8, SKILL, &mut price.items) && list(t, manager + 0xf0, COMMON, &mut price.items))
        }
        Way::Ascension => {
            price.qp = word(0xc8);
            (word(0xc4), list(t, manager + 0xd0, ASCENSION, &mut price.items) && list(t, manager + 0xe8, COMMON, &mut price.items))
        }
        Way::Grail => {
            price.qp = word(0xa8);
            price.items.push((ASCENSION, GRAIL, 1));
            (word(0xa4), true)
        }
    };
    let id = id as u16;
    let servant = growth::servant_of(t.m.memory, id);
    let paid = growth::can_pay(t.m.memory, price.qp, &price.items);
    say!(t, "portable.enhance.request Servant {id}: {} QP, {:?} (bag, number, amount); known {}, can be paid {paid}", price.qp, price.items, servant.is_some());
    let mut servant = servant.filter(|_| read && paid)?;
    let words = &mut servant.words;
    let mut times = 1;
    match way {
        Way::Level => {
            let gain = word(0xd8) as i32;
            if gain <= 0 || price.items.is_empty() {
                return None;
            }
            times = luck(word(0xdc));
            words[EXP] = words[EXP].saturating_add(gain.saturating_mul(times as i32));
            let [_, _, most] = level(t, &servant);
            servant.words[EXP] = servant.words[EXP].min(most);
        }
        Way::Skill => {
            let skill = words[SKILLS..SKILLS + 3].get_mut(word(0xc8) as usize)?;
            if *skill != word(0xcc) as i32 || !(1..MOST_SKILL).contains(skill) {
                return None;
            }
            *skill += 1;
        }
        Way::Ascension => {
            if !(0..MOST_LIMIT).contains(&words[LIMIT]) {
                return None;
            }
            words[LIMIT] += 1;
            /* the second and the third skill come with it */
            if let Some(skill) = [(1, 1), (3, 2)].iter().find(|(limit, _)| *limit == words[LIMIT]).map(|(_, skill)| *skill) {
                words[SKILLS + skill] = words[SKILLS + skill].max(1);
                words[SKILL_STEPS + skill] = words[SKILL_STEPS + skill].max(1);
            }
            let limit = words[LIMIT];
            for (look, status) in &mut servant.costumes {
                if ![1, 4, 7].contains(status) {
                    continue;
                }
                let unit = t.call(0x63_5f10, &[servant.id.into(), (*look).into()]) & 0xffff;
                let about = t.call(0x63_5f90, &[unit, 0]);
                if about != 0 && t.get32(about + 0x3d0) as i32 <= limit {
                    *status += 1;
                }
            }
        }
        Way::Grail => {
            if words[EXCEEDED] != word(0xac) as i32 {
                return None;
            }
            words[EXCEEDED] += 1;
        }
    }
    Some(Order { way, servant, price, luck: times })
}
impl Order {
    /// What the answer says besides that it went well.
    pub fn say(&self, t: Turn, answer: u64) {
        if self.way == Way::Level {
            t.set32(answer + 4, self.luck);
        }
    }
    /// The game has taken the answer: the player pays, and the Servant is changed.
    pub fn carry_out(&self, t: Turn) {
        growth::pay(t.m.memory, self.price.qp, &self.price.items);
        growth::give_servant(t, &self.servant);
        let same = growth::servant_of(t.m.memory, self.servant.id).as_ref() == Some(&self.servant);
        let [level, most, _] = level(t, &self.servant);
        say!(
            t,
            "portable.enhance.done Servant {}: level {level}/{most}, ascension {}, skills {:?}, grails {}, experience times {}; as the game has it {same}; pass={}",
            self.servant.id,
            self.servant.words[LIMIT],
            &self.servant.words[SKILLS..SKILLS + 3],
            self.servant.words[EXCEEDED],
            self.luck,
            t.pass()
        );
    }
}
/// As in `quests::Title`: a name, a table, two functions, where it is noted that it was asked, and the answer.
type Request = (&'static str, Way, u64, [u32; 2], u64, u64);
pub(super) const REQUESTS: [Request; 4] = [
    ("synthesis_svt", Way::Level, 0x140_53d0, [0xb0_41a0, 0xaf_9020], 0xa4, 0x188),
    ("synthesis_skill", Way::Skill, 0x140_5490, [0xb0_3f80, 0xaf_8ef0], 0xb4, 0x1b0),
    ("ascension", Way::Ascension, 0x140_6db0, [0xb0_05d0, 0xaf_6710], 0xb4, 0x1a8),
    ("exceed_servant", Way::Grail, 0x140_6b70, [0xb0_1240, 0xaf_6f40], 0x90, 0x160),
];
