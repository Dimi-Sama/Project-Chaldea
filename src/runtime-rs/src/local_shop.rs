//! What the shop sells, made from the game's own tables of items in the player's installation (`rom/mst_data/arms_mst_material.farc`):
//! no name, text or picture of it is in this project. Everything costs QP, which the battles give; nothing is sold for money.
use crate::card_master;
use std::{collections::BTreeMap, fmt::Write};

pub const PATH: &std::ffi::CStr = c"rom/mst_data/arms_mst_material.farc";
const OPEN: &str = "2000-01-01T00:00:00+09:00";
const CLOSE: &str = "2099-12-31T23:59:59+09:00";

/// The game's kinds of items, as its tables number them.
pub const EXPERIENCE: i32 = 1;
pub const COMMON: i32 = 2;
pub const ASCENSION: i32 = 3;
pub const SKILL: i32 = 4;
pub const COSTUME: i32 = 7;
pub const GRAIL: i32 = 15;
const GRAIL_PRICE: u32 = 3_000_000;
/// The one money of the shop, and its picture: the item 1 of the kind 0 is QP.
pub const MONEY: i32 = 1;
const PRODUCTS_OF_KIND: i32 = 10_000;

/// The tables of the archive that are sold from, and the price of one item by its rarity.
const TABLES: [(&str, i32, [u32; 5]); 4] = [
    ("arms_mst_exp_material.bin", EXPERIENCE, [5_000, 15_000, 45_000, 90_000, 150_000]),
    ("arms_mst_synthesis_cmn_material.bin", COMMON, [20_000, 40_000, 80_000, 120_000, 200_000]),
    ("arms_mst_svt_ascension_material.bin", ASCENSION, [20_000, 40_000, 60_000, 150_000, GRAIL_PRICE]),
    ("arms_mst_skill_synthesis_material.bin", SKILL, [20_000, 40_000, 60_000, 150_000, 200_000]),
];
/// A shop: its number, which of the game's pages shows it, and the kinds that it sells.
pub struct Shop {
    pub id: i32,
    pub page: i32,
    /// What its tab says.
    tab: &'static str,
    kinds: &'static [i32],
}
/// The game's page of the things that are exchanged has two tabs. Its page of costumes only knows the pieces of the month.
pub const SHOPS: [Shop; 2] = [
    Shop { id: 101, page: 11, tab: "Materials", kinds: &[EXPERIENCE, COMMON, ASCENSION, SKILL] },
    Shop { id: 102, page: 12, tab: "Costumes", kinds: &[COSTUME] },
];
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Good {
    pub kind: i32,
    /// The number of the item in its kind.
    pub item: i32,
    pub price: u32,
    pub name: String,
    pub detail: String,
    /// What it opens, when it is the right to a costume: whose, and which.
    pub costume: Option<(u16, u16)>,
}
impl Good {
    /// The number of the product, which stays the same whatever else is sold.
    pub fn product(&self) -> i32 {
        self.kind * PRODUCTS_OF_KIND + self.item
    }
}

type Rows = BTreeMap<u32, BTreeMap<String, String>>;
/// The rows of a table of lines `<table>.<row>.<field>=<value>`.
fn rows(table: &[u8]) -> Rows {
    let mut rows = Rows::new();
    for line in table.split(|&b| b == b'\n') {
        let Some((key, value)) = std::str::from_utf8(line).ok().and_then(|line| line.trim_end_matches('\r').split_once('=')) else { continue };
        let mut key = key.splitn(3, '.').skip(1);
        if let (Some(Ok(row)), Some(field)) = (key.next().map(str::parse), key.next()) {
            rows.entry(row).or_default().insert(field.into(), value.into());
        }
    }
    rows
}
fn number<T: std::str::FromStr>(row: &BTreeMap<String, String>, field: &str) -> Option<T> {
    row.get(field)?.parse().ok()
}
/// The items of a table that have a name, in the order that the game shows them.
fn items(table: &[u8], kind: i32, price: impl Fn(i32, usize) -> Option<(u32, Option<(u16, u16)>)>) -> Vec<Good> {
    let mut goods: Vec<_> = rows(table)
        .values()
        .filter_map(|row| {
            let (item, rarity) = (number(row, "item_idx_in_category").filter(|n| (1..PRODUCTS_OF_KIND).contains(n))?, number::<usize>(row, "rarity")?);
            let name = row.get("item_name").filter(|name| !name.is_empty())?.clone();
            let (price, costume) = price(item, rarity)?;
            let detail = row.get("item_detail").cloned().unwrap_or_default();
            Some((number::<i32>(row, "disp_order").unwrap_or(i32::MAX), Good { kind, item, price, name, detail, costume }))
        })
        .collect();
    goods.sort_by_key(|(order, good)| (*order, good.item));
    goods.into_iter().map(|(_, good)| good).collect()
}
/// Everything that is sold, from the archive of the game's items.
pub fn read(archive: &[u8]) -> Vec<Good> {
    let mut goods = Vec::new();
    for (name, kind, prices) in TABLES {
        let table = card_master::unpack(archive, name.as_bytes()).unwrap_or_default();
        goods.extend(items(&table, kind, |item, rarity| {
            let grail = (kind, item) == (ASCENSION, GRAIL);
            Some((if grail { GRAIL_PRICE } else { *prices.get(rarity.checked_sub(1)?)? }, None))
        }));
    }
    let rights = rows(&card_master::unpack(archive, b"arms_mst_spiritual_costume_ticket.bin").unwrap_or_default());
    /* the right to a costume that one has already is worth so much; to buy it costs twice that */
    let rights: BTreeMap<i32, (u32, Option<(u16, u16)>)> = rights
        .values()
        .filter_map(|row| {
            let worth: u32 = number(row, "qp_change_amount")?;
            Some((number(row, "item_idx_in_category")?, (worth.checked_mul(2)?, Some((number(row, "svt_id")?, number(row, "asset_sub_id")?)))))
        })
        .collect();
    let table = card_master::unpack(archive, b"arms_mst_spiritual_costume.bin").unwrap_or_default();
    goods.extend(items(&table, COSTUME, |item, _| rights.get(&item).copied()));
    goods
}

/// `text` within a JSON string. The tables write a new line as the two signs `\n`, which stay.
pub fn quoted(text: &str) -> String {
    let mut o = String::new();
    let mut signs = text.chars().peekable();
    while let Some(c) = signs.next() {
        match c {
            '\\' if signs.peek() == Some(&'n') => {
                signs.next();
                o.push_str("\\n");
            }
            '\\' | '"' => o.extend(['\\', c]),
            c if c.is_control() => {}
            c => o.push(c),
        }
    }
    o
}
impl Shop {
    pub fn sells(&self, good: &Good) -> bool {
        self.kinds.contains(&good.kind)
    }
    /// The shop without its products, as the game reads it from its server.
    pub fn json(&self) -> String {
        format!(
            "{{\"shop_id\":{},\"staff_list\":[],\"background_id\":0,\"banner_id\":0,\"bgm_id\":0,\"shop_type\":{},\"sort_index\":{0},\"start_time\":\"{OPEN}\",\
             \"end_time\":\"{CLOSE}\",\"money_list\":[{{\"money_id\":{MONEY},\"shop_disp_position\":0,\"terminal_disp_position\":0,\"icon_id\":1,\"icon_type\":0}}],\
             \"tab_name\":\"{}\"}}",
            self.id, self.page, self.tab
        )
    }
}
impl Good {
    pub fn json(&self, place: usize) -> String {
        let detail = quoted(&self.detail);
        format!(
            "{{\"product_id\":{},\"start_time\":\"{OPEN}\",\"end_time\":\"{CLOSE}\",\"icon_type\":{},\"icon_id\":{},\"sort_index\":{place},\"money_id\":{MONEY},\
             \"price\":{},\"name\":\"{}\",\"description\":\"{detail}\",\"unreleased_description\":\"\",\"detailed_description\":\"{detail}\",\"warning_message\":\"\",\
             \"background_id\":0,\"sticker_type\":0,\"voice_id\":0,\"is_disp_product_unreleased\":0,\"is_hidden_icon_unreleased\":0,\"is_hidden_name_unreleased\":0,\
             \"is_hidden_description_unreleased\":0,\"is_hidden_purchase_count_unreleased\":0,\"is_hidden_info_btn_unreleased\":0,\"is_disp_at_bottom_unreleased\":0,\
             \"recommend_lv\":0}}",
            self.product(),
            self.kind,
            self.item,
            self.price,
            quoted(&self.name)
        )
    }
}
/// What the player has of the money, in every shop: a page with two of them asks for the money of either.
pub fn money_json(qp: u32) -> String {
    let qp = qp.min(i32::MAX as u32);
    let shops = SHOPS.map(|shop| format!("{{\"shop_id\":{},\"user_money_list\":[{{\"money_id\":{MONEY},\"amount\":{qp}}}]}}", shop.id));
    format!("[{}]", shops.join(","))
}
/// Which products can be bought, and how many the player has: a costume that they have is not sold any more.
pub fn status_json<'a>(goods: impl Iterator<Item = &'a Good>, held: impl Fn(&Good) -> i32) -> String {
    let mut o = String::from("[");
    for (i, good) in goods.enumerate() {
        let held = held(good);
        let (status, left) = match good.costume {
            None => (1, -1),
            Some(_) if held > 0 => (3, 0),
            Some(_) => (1, 1),
        };
        let _ = write!(o, "{}{{\"product_id\":{},\"status\":{status},\"remaining\":{left},\"current\":{held}}}", if i > 0 { "," } else { "" }, good.product());
    }
    o + "]"
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_table_is_read() {
        let table = "t.0.item_idx_in_category=2\r\nt.0.item_name=A \"b\"\r\nt.0.item_detail=one\\ntwo\r\nt.0.rarity=3\r\nt.0.disp_order=9\r\n\
                     t.1.item_idx_in_category=1\r\nt.1.item_name=C\r\nt.1.rarity=1\r\nt.1.disp_order=10\r\n\
                     t.2.item_idx_in_category=3\r\nt.2.item_name=\r\nt.2.rarity=1\r\nt.length=3\r\n";
        let goods = items(table.as_bytes(), COMMON, |_, rarity| Some((rarity as u32 * 10, None)));
        assert_eq!(goods.iter().map(|g| (g.item, g.price)).collect::<Vec<_>>(), [(2, 30), (1, 10)]);
        assert_eq!(goods[0].product(), 20_002);
        let text = goods[0].json(1);
        assert!(text.contains(r#""name":"A \"b\"""#) && text.contains(r#""description":"one\ntwo""#));
        assert_eq!(text.matches('{').count(), 1);
    }
    #[test]
    fn a_kind_is_sold_once() {
        for kind in [EXPERIENCE, COMMON, ASCENSION, SKILL, COSTUME] {
            assert_eq!(SHOPS.iter().filter(|s| s.sells(&Good { kind, ..Good::default() })).count(), 1);
        }
    }
    #[test]
    fn what_may_be_bought() {
        let goods = [Good { kind: COMMON, item: 1, ..Good::default() }, Good { kind: COSTUME, item: 2, costume: Some((58, 6)), ..Good::default() }];
        assert_eq!(
            status_json(goods.iter(), |g| if g.kind == COSTUME { 1 } else { 12 }),
            r#"[{"product_id":20001,"status":1,"remaining":-1,"current":12},{"product_id":70002,"status":3,"remaining":0,"current":1}]"#
        );
        let money = money_json(u32::MAX);
        assert!(money.starts_with(r#"[{"shop_id":101,"user_money_list":[{"money_id":1,"amount":2147483647}]},{"shop_id":102,"#) && money.ends_with("}]}]"));
    }
}
