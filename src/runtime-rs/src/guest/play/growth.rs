//! The player's QP, points, materials and Servants. The game adds and spends all of them by itself, and then tells its server;
//! an answer of the server says how much there is. Without one the answers are empty, so that the game would go on with
//! nothing: what the player had stays, and is kept with the Master (`local_growth.rs`).
use super::{
    super::eh::machine::{Memory, R8, R9, RCX, RDX},
    PLAYER, Play, Turn, image, number, present, say, shop,
};
use crate::{
    local_growth::{self, BAGS, Growth, Servant},
    local_master::Master,
};
use std::cell::{Cell, RefCell};

/// The player is in the game.
const PRESENT: u64 = PLAYER + 1;
const QP: u64 = PLAYER + 0x3cc;
const FRIEND_POINTS: u64 = PLAYER + 0x3bc;
const PRISMS: u64 = PLAYER + 0x3ac;
/// The amounts by number, and the game's function that takes a server's list for it.
const AMOUNTS: [(u64, u64); BAGS] = [
    (PLAYER + 0x2e0, 0xb7_1410), /* experience */
    (PLAYER + 0x2f0, 0xb7_1410), /* common */
    (PLAYER + 0x300, 0xb7_1410), /* ascension */
    (PLAYER + 0x310, 0xb7_1410), /* skills */
    (PLAYER + 0x320, 0xb7_1890), /* items */
    (PLAYER + 0x330, 0xb7_1590), /* tickets for materials */
    (PLAYER + 0x340, 0xb7_1a10), /* tickets for Servants */
    (PLAYER + 0x350, 0xb7_1710), /* tokens */
];
const SERVANTS: u64 = PLAYER + 0x388;
const MOST_NODES: usize = 4096;
const MOST_LIST: u64 = 256;
/// The bytes of a Servant in a server's answer.
const ELEMENT: u64 = 0x108;
/// The player is looked at once in so many passes.
const EVERY: u32 = 60;

#[derive(Default)]
pub(super) struct State {
    /// What is stored, from when the game has it until the player leaves.
    kept: RefCell<Option<Growth>>,
    refused: Cell<u32>,
    stored: Cell<u32>,
    /// The original reading of the deck runs, called from here.
    inside: Cell<bool>,
}
impl State {
    pub fn reset(&self) {
        self.kept.take();
    }
}

/// The nodes of one of the game's sorted trees, in their order. None when it cannot be one.
fn nodes(m: Memory, tree: u64) -> Option<Vec<u64>> {
    let head = m.get::<u64>(tree);
    if head == 0 {
        return Some(Vec::new());
    }
    let end = |node: u64| node == 0 || m.get::<u8>(node + 0x19) != 0;
    let (mut found, mut above, mut at) = (Vec::new(), Vec::new(), m.get::<u64>(head + 8));
    while !end(at) || !above.is_empty() {
        if found.len() + above.len() > MOST_NODES {
            return None;
        }
        if end(at) {
            let node = above.pop()?;
            found.push(node);
            at = m.get(node + 0x10);
        } else {
            above.push(at);
            at = m.get(at);
        }
    }
    Some(found)
}
/// The elements of one of the game's lists.
fn list<T>(m: Memory, at: u64, bytes: u64, read: impl Fn(u64) -> T) -> Option<Vec<T>> {
    let (first, end) = (m.get::<u64>(at), m.get::<u64>(at + 8));
    let count = end.checked_sub(first)? / bytes;
    (count <= MOST_LIST).then(|| (0..count).map(|i| read(first + i * bytes)).collect())
}
fn servant(m: Memory, node: u64) -> Option<Servant> {
    let s = node + 0x28;
    let mut words = [0; local_growth::WORDS];
    /* two numbers and four lists of three, as they lie there */
    for (i, word) in words[..14].iter_mut().enumerate() {
        *word = m.get(s + 4 * i as u64);
    }
    for (word, at) in words[14..].iter_mut().zip([0x38, 0x40, 0, 0x88, 0xe0, 0xe4, 0xe8, 0]) {
        *word = m.get(s + at);
    }
    words[16] = i32::from(m.get::<u8>(s + 0x44) != 0);
    words[21] = i32::from(m.get::<u8>(s + 0xec) != 0);
    Some(Servant {
        id: m.get(node + 0x20),
        words,
        looks: [m.get(s + 0x68), m.get(s + 0x6a)],
        picture: m.get(s + 0x8c),
        pictures: list(m, s + 0x90, 2, |at| m.get(at))?,
        costumes: list(m, s + 0x70, 8, |at| (m.get(at), m.get(at + 4)))?,
        flavors: list(m, s + 0xc8, 4, |at| m.get(at))?,
        talks: std::array::from_fn(|i| m.get(s + 0xa8 + i as u64)),
    })
}
/// What the player has now, and the numbers of everything that is counted, also of what there is none of.
fn read(m: Memory) -> Option<(Growth, [Vec<i32>; BAGS])> {
    let mut known: [Vec<i32>; BAGS] = Default::default();
    let mut growth = Growth { qp: m.get(QP), friend_points: m.get(FRIEND_POINTS), prisms: m.get(PRISMS), ..Growth::default() };
    for ((bag, known), (tree, _)) in growth.bags.iter_mut().zip(&mut known).zip(AMOUNTS) {
        for node in nodes(m, tree)? {
            let (id, amount) = (m.get(node + 0x1c), m.get(node + 0x20));
            known.push(id);
            if amount != 0 {
                bag.push((id, amount));
            }
        }
    }
    growth.servants = nodes(m, SERVANTS)?.into_iter().map(|node| servant(m, node)).collect::<Option<_>>()?;
    Some((growth, known))
}

/// One of the Servants, through the game's own reader of a server's. What the player chose (the support skill, the looks, the
/// picture) it takes only where nothing is chosen, and a card has already chosen for a Servant who is there.
pub(super) fn give_servant(t: Turn, servant: &Servant) {
    if let Some(s) = node_of(t.m.memory, servant.id).map(|node| node + 0x28) {
        if servant.words[14] >= 0 {
            t.set32(s + 0x38, u32::MAX);
        }
        for (at, chosen) in [(0x68, servant.looks[0]), (0x6a, servant.looks[1]), (0x8c, servant.picture)] {
            if chosen != u16::MAX {
                t.m.memory.set(s + at, u16::MAX);
            }
        }
    }
    let text = servant.json();
    t.with_room(text.len() as u64 + ELEMENT + 0x40, |room| {
        let (json, element, copy) = (room, room + 0x20, room + 0x20 + ELEMENT);
        t.clear(room, 0x20 + ELEMENT);
        t.write(copy, text.as_bytes());
        t.call(0x16_a5e0, &[json, copy, text.len() as u64]);
        t.call(0xed_4d30, &[element, json]);
        t.call(0xb8_d170, &[PLAYER, element, 1]);
        t.call(0xad_5010, &[element]);
        t.call(0x12_16a0, &[json]);
    });
}
fn node_of(m: Memory, id: u16) -> Option<u64> {
    nodes(m, SERVANTS)?.into_iter().find(|node| m.get::<u16>(node + 0x20) == id)
}
pub(super) fn servant_of(m: Memory, id: u16) -> Option<Servant> {
    node_of(m, id).and_then(|node| servant(m, node))
}
/// Where it is noted how far a Servant has a costume.
pub(super) fn costume(m: Memory, servant: u16, look: u16) -> Option<u64> {
    let node = node_of(m, servant)?;
    let (first, end) = (m.get::<u64>(node + 0x28 + 0x70), m.get::<u64>(node + 0x28 + 0x78));
    if end < first || (end - first) / 8 > MOST_LIST {
        return None;
    }
    (first..end).step_by(8).find(|at| m.get::<u16>(*at) == look).map(|at| at + 4)
}
/// Where the amount of a thing in one of the bags is.
fn amount(m: Memory, bag: usize, id: i32) -> Option<u64> {
    nodes(m, AMOUNTS[bag].0)?.into_iter().find(|node| m.get::<i32>(node + 0x1c) == id).map(|node| node + 0x20)
}
pub(super) fn can_pay(m: Memory, qp: u32, items: &[(usize, i32, i32)]) -> bool {
    m.get::<u32>(QP) >= qp && items.iter().all(|&(bag, id, n)| n > 0 && amount(m, bag, id).is_some_and(|at| m.get::<i32>(at) >= n))
}
pub(super) fn pay(m: Memory, qp: u32, items: &[(usize, i32, i32)]) {
    m.set(QP, m.get::<u32>(QP).saturating_sub(qp));
    for &(bag, id, n) in items {
        if let Some(at) = amount(m, bag, id) {
            m.set(at, (m.get::<i32>(at) - n).max(0));
        }
    }
}
pub(super) fn held(m: Memory, bag: usize, id: i32) -> i32 {
    amount(m, bag, id).map_or(0, |at| m.get(at))
}
/// The game counts only what the player has had once: the amount goes in as its server would say it.
pub(super) fn earn(t: Turn, bag: usize, id: i32, n: i32) {
    let now = [(id, held(t.m.memory, bag, id).saturating_add(n))];
    set_amounts(t, AMOUNTS[bag], &now);
}
/// Gives the game amounts by number, through its own function for a server's.
fn set_amounts(t: Turn, (tree, take): (u64, u64), amounts: &[(i32, i32)]) {
    let bytes = 8 * amounts.len() as u64;
    t.with_room(bytes + 0x20, |room| {
        let first = room + 0x20;
        t.write(first, &amounts.iter().flat_map(|(id, amount)| [id.to_le_bytes(), amount.to_le_bytes()].concat()).collect::<Vec<_>>());
        for (at, value) in [(0, first), (8, first + bytes), (16, first + bytes)] {
            t.set64(room + at, value);
        }
        t.call(take, &[PLAYER, room, tree]);
    });
}
pub(super) fn earn_qp(m: Memory, amount: u32) {
    m.set(QP, qp(m).saturating_add(amount));
}
pub(super) fn qp(m: Memory) -> u32 {
    m.get(QP)
}
/// Whether the player's record is kept at all.
pub(super) fn is_kept(t: Turn) -> bool {
    t.play.growth.kept.borrow().is_some()
}
/// The player has come in: they get what is stored. When the game does not have it afterwards, nothing is stored from it.
pub(super) fn give(t: Turn) {
    let play = t.play;
    play.growth.reset();
    if !play.choices.growth {
        return;
    }
    let Some(storage) = play.storage() else { return };
    let stored = local_growth::load(storage);
    let Ok(stored) = stored else {
        return say!(t, "portable.growth.refused the stored record cannot be read (status {}): it is left alone", number(&stored));
    };
    if !stored.is_empty() {
        t.set32(QP, stored.qp);
        t.set32(FRIEND_POINTS, stored.friend_points);
        t.set32(PRISMS, stored.prisms);
        stored.bags.iter().zip(AMOUNTS).filter(|(bag, _)| !bag.is_empty()).for_each(|(bag, to)| set_amounts(t, to, bag));
        stored.servants.iter().for_each(|servant| give_servant(t, servant));
    }
    let Some((now, known)) = read(t.m.memory) else {
        return say!(t, "portable.growth.refused the player's record cannot be read: nothing will be stored");
    };
    let same = stored.is_empty() || (now.qp, now.friend_points, now.prisms, &now.bags) == (stored.qp, stored.friend_points, stored.prisms, &stored.bags);
    let missing = stored.servants.iter().find(|s| now.servants.binary_search_by_key(&s.id, |n| n.id).map(|i| &now.servants[i]) != Ok(s));
    if let Some(missing) = missing {
        let has = now.servants.iter().find(|n| n.id == missing.id);
        say!(t, "portable.growth.differs stored {missing:?}, the game has {has:?}");
    }
    if !same || !now.follows(&stored, |bag, id| known[bag].contains(&id)) {
        return say!(t, "portable.growth.refused the game did not take what is stored: nothing will be stored; pass={}", t.pass());
    }
    say!(
        t,
        "portable.growth.load qp {} friend points {} prisms {}, {} kind(s) of materials, {} Servant(s) stored; the game counts {} Servant(s); pass={}",
        stored.qp,
        stored.friend_points,
        stored.prisms,
        stored.bags.iter().map(Vec::len).sum::<usize>(),
        stored.servants.len(),
        now.servants.len(),
        t.pass()
    );
    play.growth.kept.replace(Some(stored));
    shop::costumes(t);
    present::count(play, t.m.memory);
}

/// Lets the game take an answer that says nothing about the player's points, and gives them back.
pub(super) fn through(t: Turn, take: impl FnOnce()) {
    if t.play.growth.kept.borrow().is_none() {
        return take();
    }
    let points = [QP, FRIEND_POINTS, PRISMS].map(|at| (at, t.get32(at)));
    take();
    points.iter().for_each(|(at, points)| t.set32(*at, *points));
    present::count(t.play, t.m.memory);
}

/// The game makes its list of Servants anew from the cards in the deck, all as they were when they were printed: what they
/// are now is stored before.
pub(super) fn deck(t: Turn) {
    if is_kept(t) {
        store(t.play, t.m.memory);
    }
}
/// Right after it the game puts all of them back to their first skill levels and support skill. A server would then say what
/// has become of them: they get back what they had.
pub(super) fn deck_done(t: Turn, function: u32) -> bool {
    let growth = &t.play.growth;
    if growth.inside.get() || !is_kept(t) {
        return false;
    }
    growth.inside.set(true);
    let result = t.call(function.into(), &[RCX, RDX, R8, R9].map(|register| t.m.general(register)));
    growth.inside.set(false);
    let known = growth.kept.borrow().as_ref().map(|kept| kept.servants.clone()).unwrap_or_default();
    let mut back = 0;
    for old in &known {
        if let Some(card) = servant_of(t.m.memory, old.id) {
            give_servant(t, &old.with_card(&card));
            back += 1;
        }
    }
    shop::costumes(t);
    say!(t, "portable.growth.deck {back} of {} Servant(s) are in the deck and have what they had; pass={}", known.len(), t.pass());
    t.answer(result)
}

/// The server of the arcades told the game what is closed. Without it the game closes the choice of a Servant's look and of
/// their command cards' (Details > Battle Character); that server had both open.
const LOOKS_CLOSED: [u64; 2] = [image(0x1c7_b0d4), image(0x1c7_b0d8)];

/// Looks at the player from time to time while they are in the menus, where they spend what they have.
pub(super) fn watch(play: &Play, m: Memory) {
    if play.pass().is_multiple_of(EVERY) {
        for at in LOOKS_CLOSED {
            if m.get::<u32>(at) == 1 {
                m.set(at, 0u32);
            }
        }
        store(play, m);
    }
}
/// Whether `store_after_present` has the preconditions needed to persist a Present Box reward.
pub(super) fn can_store_after_present(play: &Play, m: Memory) -> bool {
    play.growth.kept.borrow().is_some()
        && m.get::<u8>(PRESENT) != 0
        && play.storage().is_some_and(|storage| Master::load(storage).is_ok_and(|master| master.card_count > 0))
}
/// Stores what has changed since the last time, while keeping the empty-deck `left` guard for passive polls.
pub(super) fn store(play: &Play, m: Memory) {
    store_inner(play, m, false);
}
/// Stores growth immediately after claiming a Present Box reward, even if 0 Servants are currently in the deck.
pub(super) fn store_after_present(play: &Play, m: Memory) -> bool {
    store_inner(play, m, true)
}
fn store_inner(play: &Play, m: Memory, allow_empty_servants: bool) -> bool {
    if play.growth.kept.borrow().is_none() || m.get::<u8>(PRESENT) == 0 {
        if allow_empty_servants {
            say!(
                play,
                "portable.growth.present_not_stored kept={} present={}: cannot persist growth after taking present; pass={}",
                play.growth.kept.borrow().is_some(),
                m.get::<u8>(PRESENT),
                play.pass()
            );
        }
        return false;
    }
    let Some(storage) = play.storage() else {
        if allow_empty_servants {
            say!(play, "portable.growth.present_not_stored no writable storage: cannot persist growth after taking present; pass={}", play.pass());
        }
        return false;
    };
    let Some((mut now, known)) = read(m) else {
        if allow_empty_servants {
            say!(play, "portable.growth.present_not_stored player record unreadable: cannot persist growth after taking present; pass={}", play.pass());
        }
        return false;
    };
    let mut kept = play.growth.kept.borrow_mut();
    let Some(old) = kept.as_ref().filter(|old| **old != now) else { return true };
    /* only the Servants whose cards are in the deck are there; there are none at all once the player has left */
    let left = !allow_empty_servants && now.servants.is_empty() && !old.servants.is_empty();
    now.with_absent(old);
    if *old == now {
        return true;
    }
    if left || !now.follows(old, |bag, id| known[bag].contains(&id)) || !Master::load(storage).is_ok_and(|m| m.card_count > 0) {
        if allow_empty_servants || super::few(&play.growth.refused, 4) {
            say!(play, "portable.growth.kept the player's record is not the one that was stored: left as it is; pass={}", play.pass());
        }
        return false;
    }
    let stored = local_growth::put(storage, &now);
    if super::few(&play.growth.stored, 64) || stored.is_err() {
        say!(
            play,
            "portable.growth.store status {}: qp {} -> {}, friend points {}, prisms {}, {} kind(s) of materials, {} Servant(s); pass={}",
            number(&stored),
            old.qp,
            now.qp,
            now.friend_points,
            now.prisms,
            now.bags.iter().map(Vec::len).sum::<usize>(),
            now.servants.len(),
            play.pass()
        );
    }
    if stored.is_ok() {
        *kept = Some(now);
        true
    } else {
        false
    }
}
