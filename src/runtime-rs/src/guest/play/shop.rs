//! The shop. The game asks a server which shops there are, what the player may still buy, and to buy it; all of that is answered
//! here from the catalogue (`local_shop.rs`), and the game's own screens show it. Buying for money stays unanswered.
use super::{PLAYER, Play, Turn, growth, image, say};
use crate::{
    boot_files::ffi::*,
    card_master,
    local_shop::{self, COSTUME, Good, SHOPS},
};

/// The game's list of shops: where it is, and its two functions that are told when it is new.
const SHOP_LIST: u64 = image(0x1c5_0910);
const TOLD: [u64; 2] = [0x48, 0x50];
/// The bytes of a shop and of a product as a server's answer has them.
const SHOP: usize = 0xd8;
const PRODUCT: usize = 0x140;
/// The list of a shop's products, the time it opens, and where the time of the list is.
const PRODUCTS: u64 = 0xa0;
const OPENS: u64 = 0x38;
/// In the answers: the player's data, and the lists of what may be bought.
const PLAYER_DATA: u64 = 8;
const SHOP_MONEY: u64 = 0xc0;
const STATUS: u64 = 0x340;
/// In the game's data of the player: they have an account on its web site.
const REGISTERED: u64 = 0x1_afc0;

/// The catalogue, read once.
pub(super) fn goods(play: &Play) -> &[Good] {
    play.goods.get_or_init(|| {
        let archive = read_file(play, local_shop::PATH);
        let goods = local_shop::read(&archive);
        say!(play, "portable.shop.catalogue {} thing(s) to buy, from the installation's table of items ({} byte(s))", goods.len(), archive.len());
        goods
    })
}
/// A file of the installation, up to the size of a table; empty when there is none.
pub(super) fn read_file(play: &Play, path: &std::ffi::CStr) -> Vec<u8> {
    let files = play.host.files;
    let mut archive = Vec::new();
    if files.is_null() {
        return archive;
    }
    // SAFETY: the promise of `fgo_play_create`: the files are there, and no other thread uses them with their lock held.
    unsafe {
        (play.host.files_lock)(1);
        let file = fgo_boot_files_open(files, path.as_ptr(), c"rb".as_ptr());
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
    archive
}

/// The game takes `text` with one of its own readers, into `to`.
pub(super) fn read_json(t: Turn, reader: u64, to: u64, text: &str) {
    t.with_room(0x40, |json| {
        t.clear(json, 0x40);
        t.call(0x16_a5e0, &[json, text.as_ptr() as u64, text.len() as u64]);
        t.call(reader, &[to, json]);
        t.call(0x12_16a0, &[json]);
    });
}
/// The same for a list that is still empty at `to`.
pub(super) fn read_list(t: Turn, reader: u64, to: u64, text: &str) {
    t.with_room(0x40, |list| {
        t.clear(list, 0x40);
        read_json(t, reader, list, text);
        for at in [0, 8, 16] {
            t.set64(to + at, t.get64(list + at));
        }
    });
}

/// The game wants its list of shops anew: it gets ours.
pub(super) fn refresh(t: Turn) -> bool {
    let list = t.get64(SHOP_LIST);
    let goods = goods(t.play);
    if list == 0 || goods.is_empty() {
        return false;
    }
    /* numbers of 8 bytes, for the alignment that the game expects */
    let mut shops = vec![0u64; SHOPS.len() * SHOP / 8];
    let first = shops.as_mut_ptr() as u64;
    let mut products = Vec::new();
    let place = |i: usize| first + (i * SHOP) as u64;
    for (i, shop) in SHOPS.iter().enumerate() {
        read_json(t, 0xee_7740, place(i), &shop.json());
        let sold: Vec<_> = goods.iter().filter(|good| shop.sells(good)).collect();
        let mut room = vec![0u64; sold.len() * PRODUCT / 8];
        let start = room.as_mut_ptr() as u64;
        for (n, good) in sold.iter().enumerate() {
            read_json(t, 0xee_8320, start + (n * PRODUCT) as u64, &good.json(n + 1));
        }
        let end = start + (room.len() * 8) as u64;
        for (at, value) in [(0, start), (8, end), (16, end)] {
            t.set64(place(i) + PRODUCTS + at, value);
        }
        products.push((start, end, room));
    }
    let mut answer = [0u64; 0xb0 / 8];
    let whole = answer.as_mut_ptr() as u64;
    for at in (0..0x28).step_by(8) {
        t.set64(whole + 8 + at, t.get64(first + OPENS + at));
    }
    let end = first + (shops.len() * 8) as u64;
    for (at, value) in [(0x30, first), (0x38, end), (0x40, end)] {
        t.set64(whole + at, value);
    }
    t.call(0x65_b420, &[list, whole]);
    /* the game has its own copy: ours ends, but for the room that it did not give */
    for (i, (start, end, _)) in products.iter().enumerate() {
        t.with_room(0x20, |room| t.call(0x50_beb0, &[*start, *end, room, room]));
        for at in [0, 8, 16] {
            t.set64(place(i) + PRODUCTS + at, 0);
        }
        t.call(0x50_f1f0, &[place(i)]);
    }
    for at in TOLD {
        let told = t.get64(list + at);
        if told != 0 {
            t.call(super::in_image(told), &[]);
        }
    }
    let count = t.get64(list + 0x10).wrapping_sub(t.get64(list + 8)) / SHOP as u64;
    say!(t, "portable.shop.list {count} shop(s) given to the game's list; pass={}", t.pass());
    t.answer(0)
}

/// The first time on this page, the game explains the tickets that its server sold there: not what is sold here.
pub(super) fn no_help(t: Turn) -> bool {
    [0x40, 0x41].contains(&(t.this() as u8)) && t.answer(0)
}

/// What the player buys.
pub(super) struct Order {
    good: Good,
    count: u32,
    price: u32,
}
/// What the request of `manager` buys. None when there is no such product, or it cannot be paid or taken.
pub(super) fn order(t: Turn, manager: u64) -> Option<Order> {
    let [shop, product, count] = [0x80, 0x84, 0x88].map(|at| t.get32(manager + at));
    let shop_known = SHOPS.iter().find(|s| s.id as u32 == shop);
    let good = goods(t.play).iter().find(|good| good.product() as u32 == product && shop_known.is_some_and(|s| s.sells(good)));
    let price = good.and_then(|good| good.price.checked_mul(count)).filter(|_| (1..=999).contains(&count));
    let paid = price.is_some_and(|price| growth::can_pay(t.m.memory, price, &[]));
    let room = good.is_some_and(|good| can_take(t, good, count));
    say!(t, "portable.shop.request shop {shop} product {product} x{count}: price {price:?}, can be paid {paid}, can be taken {room}; pass={}", t.pass());
    (paid && room).then_some(Order { good: good?.clone(), count, price: price? })
}
fn can_take(t: Turn, good: &Good, count: u32) -> bool {
    match good.kind {
        COSTUME => count == 1 && costume(t, good).is_some() && !is_sold(t, good),
        _ => true,
    }
}
/// The player's bag of a kind of items.
pub(super) fn bag(kind: i32) -> usize {
    (kind - local_shop::EXPERIENCE) as usize
}
/// Where it is noted how far the player has the costume that is sold here.
fn costume(t: Turn, good: &Good) -> Option<u64> {
    good.costume.and_then(|(servant, look)| growth::costume(t.m.memory, servant, look))
}
/// How many the player has of a product.
fn held(t: Turn, good: &Good) -> i32 {
    match good.kind {
        COSTUME => is_sold(t, good).into(),
        kind => growth::held(t.m.memory, bag(kind), good.item),
    }
}
/// A costume that the player has.
fn is_sold(t: Turn, good: &Good) -> bool {
    costume(t, good).is_some_and(|at| t.get32(at) == UNLOCKED)
}
/// The game marks each costume of a Servant: 4 and 5 are those whose right is still to be had in the shop, before and after the
/// ascension that they need; 7 and 8 the same with the right; 9 is unlocked. A card says that all of them can be unlocked: those
/// that are sold must be bought.
const UNLOCKED: u32 = 9;
pub(super) fn costumes(t: Turn) {
    for at in goods(t.play).iter().filter_map(|good| costume(t, good)) {
        let status = t.get32(at);
        if [7, 8].contains(&status) {
            t.set32(at, status - 3);
        }
    }
}
/// The player unlocks a costume that is not sold, for the Servant and the look in the request of `manager`.
pub(super) fn unlock(t: Turn, manager: u64) -> Option<Unlock> {
    let [servant, look] = [0x80, 0x82].map(|at| u16::from_le_bytes(t.bytes(manager + at)));
    let at = growth::costume(t.m.memory, servant, look);
    let status = at.map(|at| t.get32(at));
    say!(t, "portable.costume.request Servant {servant}, costume {look}: status {status:?}; pass={}", t.pass());
    at.filter(|_| status == Some(UNLOCKED - 1)).map(Unlock)
}
pub(super) struct Unlock(u64);
impl Unlock {
    pub fn carry_out(&self, t: Turn) {
        t.set32(self.0, UNLOCKED);
    }
}
impl Order {
    pub fn carry_out(&self, t: Turn) {
        growth::pay(t.m.memory, self.price, &[]);
        if self.good.kind == COSTUME {
            costume(t, &self.good).into_iter().for_each(|at| t.set32(at, UNLOCKED));
        } else {
            growth::earn(t, bag(self.good.kind), self.good.item, self.count as i32);
        }
        say!(t, "portable.shop.bought kind {} item {} x{} for {} QP; pass={}", self.good.kind, self.good.item, self.count, self.price, t.pass());
    }
}
/// What the answer says to a player who is in `shop`: their money there, once they have paid `order`, and what they may buy.
pub(super) fn fill(t: Turn, answer: u64, shop: u32, order: Option<&Order>) {
    let qp = growth::qp(t.m.memory).saturating_sub(order.map_or(0, |order| order.price));
    /* costumes were only for those who had registered on the web site of the arcades, which is no more */
    t.write(PLAYER + REGISTERED, &[1]);
    read_list(t, 0xe7_e150, answer + PLAYER_DATA + SHOP_MONEY, &local_shop::money_json(qp));
    if let Some(shop) = SHOPS.iter().find(|s| s.id as u32 == shop) {
        let sold = goods(t.play).iter().filter(|good| shop.sells(good) && (good.kind != COSTUME || costume(t, good).is_some()));
        read_list(
            t,
            0xe8_35d0,
            answer + STATUS,
            &local_shop::status_json(sold, |good| held(t, good) + order.filter(|order| order.good == *good).map_or(0, |order| order.count as i32)),
        );
    }
}
