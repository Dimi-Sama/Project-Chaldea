//! The Present Box of a player without a server: one present to begin with, and one for every quest that they clear for the first
//! time. Which presents there are follows from how many quests are cleared; only what has become of them is stored.
use crate::{
    Status,
    blob::{Blobs, Result, seal, unseal},
    local_shop::{ASCENSION, COMMON, GRAIL, Good, SKILL, quoted},
};
use std::{collections::BTreeMap, ffi::CStr, fmt::Write};

pub const KEY: &CStr = c"presents.local";
const MAGIC: &[u8; 4] = b"FPRS";
const MOST: usize = 4000;
const NEVER: &str = "2099-12-31T23:59:59+09:00";
/// The kind and the number of QP among the game's items.
pub const SUPPLY: i32 = 0;
pub const QP: i32 = 1;
const WELCOME: u32 = 1_000_000;
const REWARD: u32 = 300_000;
/// Every so many presents there is a Holy Grail.
const GRAIL_EVERY: u16 = 10;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Fate {
    Taken = 1,
    Removed = 2,
}
/// What has become of the presents, by their numbers, and when, in seconds since 1970.
pub type Fates = BTreeMap<u16, (Fate, u32)>;
const BYTES: usize = 7;

/// Never written = nothing was taken yet.
pub fn load(store: &dyn Blobs) -> Result<Fates> {
    let blob = match store.read(KEY, 12 + BYTES * MOST) {
        Ok(blob) => blob,
        Err(Status::Unavailable) => return Ok(Fates::new()),
        Err(e) => return Err(e),
    };
    let body = unseal(&blob, MAGIC).filter(|b| b.len().is_multiple_of(BYTES)).ok_or(Status::Invalid)?;
    let read = |b: &[u8; BYTES]| {
        let fate = match b[2] {
            1 => Fate::Taken,
            2 => Fate::Removed,
            _ => return Err(Status::Invalid),
        };
        Ok((u16::from_le_bytes([b[0], b[1]]), (fate, u32::from_le_bytes([b[3], b[4], b[5], b[6]]))))
    };
    body.as_chunks::<BYTES>().0.iter().map(read).collect()
}
pub fn put(store: &dyn Blobs, fates: &Fates) -> Result<()> {
    if fates.len() > MOST {
        return Err(Status::Invalid);
    }
    let body: Vec<u8> = fates.iter().flat_map(|(id, (fate, time))| [&id.to_le_bytes()[..], &[*fate as u8], &time.to_le_bytes()].concat()).collect();
    store.write(KEY, &seal(MAGIC, &body))
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Present {
    pub id: u16,
    pub kind: i32,
    pub item: i32,
    pub amount: u32,
    name: String,
}
/// The presents of a player who has cleared so many quests; what they give is taken from what the shop sells.
pub fn presents(cleared: usize, goods: &[Good]) -> Vec<Present> {
    let of = |kinds: &[i32]| goods.iter().filter(|g| kinds.contains(&g.kind) && g.item != GRAIL).collect::<Vec<_>>();
    let (common, gems) = (of(&[COMMON]), of(&[ASCENSION, SKILL]));
    let grail = goods.iter().find(|g| (g.kind, g.item) == (ASCENSION, GRAIL));
    let money = |id, amount| Present { id, kind: SUPPLY, item: QP, amount, name: "QP".into() };
    let thing = |id, good: &Good, amount| Present { id, kind: good.kind, item: good.item, amount, name: good.name.clone() };
    (1..=cleared.min(MOST - 1) as u16 + 1)
        .map(|id| match (id - 1, grail) {
            (0, _) => money(id, WELCOME),
            (n, Some(grail)) if n % GRAIL_EVERY == 0 => thing(id, grail, 1),
            /* seven steps on each time: no two of a kind follow each other */
            (n, _) if n % 3 == 1 && !common.is_empty() => thing(id, common[usize::from(n) * 7 % common.len()], 5),
            (n, _) if n % 3 == 2 && !gems.is_empty() => thing(id, gems[usize::from(n) * 7 % gems.len()], 3),
            _ => money(id, REWARD),
        })
        .collect()
}
impl Present {
    fn json(&self) -> String {
        let (title, name) = (if self.id == 1 { "Welcome, Master" } else { "Quest cleared" }, quoted(&self.name));
        format!(
            "{{\"present_box_id\":{},\"content_type\":1,\"content_param0\":{1},\"content_param1\":{2},\"content_param2\":{3},\"content_param3\":0,\"content_param4\":0,\
             \"content_param5\":0,\"content_param6\":0,\"content_param7\":0,\"content_param8\":0,\"amount\":{3},\"icon_type\":{1},\"icon_id\":{2},\
             \"expiration_date\":\"{NEVER}\",\"title\":\"{title}\",\"message\":\"{name} x{3}\",\"deletable\":1}}",
            self.id, self.kind, self.item, self.amount
        )
    }
}
/// The time as the game's server writes it, in Japan.
fn date(seconds: u32) -> String {
    let seconds = u64::from(seconds) + 9 * 3600;
    let (days, time) = (seconds / 86400, seconds % 86400);
    /* the years are counted from March, so that a leap day is their last */
    let since = days + 719_468;
    let (era, day) = (since / 146_097, since % 146_097);
    let year = (day - day / 1460 + day / 36_524 - day / 146_096) / 365;
    let day = day - (365 * year + year / 4 - year / 100);
    let month = (5 * day + 2) / 153;
    let (day, month) = (day - (153 * month + 2) / 5 + 1, if month < 10 { month + 3 } else { month - 9 });
    let year = era * 400 + year + u64::from(month <= 2);
    format!("{year:04}-{month:02}-{day:02}T{:02}:{:02}:{:02}+09:00", time / 3600, time / 60 % 60, time % 60)
}
/// The presents that were taken or removed, the last one first.
pub fn past_json(presents: &[Present], fates: &Fates, fate: Fate) -> String {
    let mut past: Vec<_> = presents.iter().filter_map(|p| fates.get(&p.id).filter(|(f, _)| *f == fate).map(|(_, time)| (*time, p))).collect();
    past.sort_by_key(|(time, p)| std::cmp::Reverse((*time, p.id)));
    let rows: Vec<_> = past
        .iter()
        .map(|(time, p)| {
            let (time, title) = (date(*time), quoted(&p.name));
            let when = if fate == Fate::Taken { "used_time" } else { "removed_time" };
            format!("{{\"{when}\":\"{time}\",\"amount\":{},\"icon_type\":{},\"icon_id\":{},\"title\":\"{title}\"}}", p.amount, p.kind, p.item)
        })
        .collect();
    format!("[{}]", rows.join(","))
}
/// A list of presents as the game reads it from its server.
pub fn list_json<'a>(presents: impl Iterator<Item = &'a Present>) -> String {
    let mut o = String::from("[");
    for (i, present) in presents.enumerate() {
        let _ = write!(o, "{}{}", if i > 0 { "," } else { "" }, present.json());
    }
    o + "]"
}

#[cfg(test)]
mod tests {
    use super::*;

    fn goods() -> Vec<Good> {
        let good = |kind, item| Good { kind, item, name: format!("{kind}/{item}"), ..Good::default() };
        vec![good(COMMON, 1), good(COMMON, 2), good(COMMON, 3), good(ASCENSION, 1), good(ASCENSION, GRAIL), good(SKILL, 4), good(SKILL, 5)]
    }
    #[test]
    fn presents_only_grow() {
        let all = presents(40, &goods());
        assert_eq!(all.len(), 41);
        assert_eq!((all[0].kind, all[0].item, all[0].amount), (SUPPLY, QP, WELCOME));
        for cleared in 0..40 {
            assert_eq!(presents(cleared, &goods()), all[..=cleared]);
        }
        let grails: Vec<_> = all.iter().filter(|p| p.kind == ASCENSION && p.item == GRAIL).map(|p| p.id).collect();
        assert_eq!(grails, [11, 21, 31, 41]);
        /* without the game's tables there is still something */
        assert!(presents(9, &[]).iter().all(|p| p.kind == SUPPLY));
    }
    #[test]
    fn dates() {
        assert_eq!(date(0), "1970-01-01T09:00:00+09:00");
        assert_eq!(date(951_782_400), "2000-02-29T09:00:00+09:00");
        assert_eq!(date(1_798_729_200), "2027-01-01T00:00:00+09:00");
        assert_eq!(date(1_798_729_199), "2026-12-31T23:59:59+09:00");
    }
    #[test]
    fn past() {
        let fates = Fates::from([(1, (Fate::Taken, 5)), (2, (Fate::Removed, 6)), (3, (Fate::Taken, 7))]);
        let text = past_json(&presents(4, &goods()), &fates, Fate::Taken);
        assert_eq!(text.matches("used_time").count(), 2);
        assert!(text.find("1970-01-01T09:00:07") < text.find("1970-01-01T09:00:05"));
        assert_eq!(past_json(&presents(4, &goods()), &fates, Fate::Removed).matches("removed_time").count(), 1);
    }
}
