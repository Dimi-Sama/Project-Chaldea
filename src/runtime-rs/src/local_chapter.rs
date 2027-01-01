//! What a title server said of the chapters of Grand Order: that the players have brought down the Demon God Pillar together, so
//! that its last battle is open, and up to which chapter a player has skipped.
use crate::{
    Status,
    blob::{Blobs, Result, get32, seal, unseal},
    local_quest::Record,
};
use std::ffi::CStr;

pub const KEY: &CStr = c"chapter.local";
const MAGIC: &[u8; 4] = b"FCHP";
/// Fuyuki is 0, the last one 8; the events have numbers from 8000 on.
pub const LAST: i32 = 8;
const OPEN: &str = "2000-01-01T00:00:00+09:00";
/// The common battle is over: its node is gone, and the last battle is there.
const DEFEATED: i32 = 2;

/// The boss of a chapter's last battle.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Boss {
    pub singularity: i32,
    pub id: i32,
}
impl Boss {
    /// From a rom/single quest_prop text, if it is the last battle of a chapter.
    pub fn parse(text: &[u8]) -> Option<Self> {
        let value = |key: &str| text.split(|&c| c == b'\n').find_map(|line| line.strip_prefix(key.as_bytes())).and_then(|v| std::str::from_utf8(v).ok()).map(str::trim);
        if value("quest_type=")? != "BOSS_FINAL" {
            return None;
        }
        let singularity = value("singular_point_id=")?.parse().ok().filter(|n| (0..=LAST).contains(n))?;
        let symbol = value("quest_symbol=")?.strip_prefix("QST_BOSS_")?;
        let id = symbol.split('_').next()?.parse().ok().filter(|n| (1..=99999).contains(n))?;
        Some(Self { singularity, id })
    }
}
/// `quest_boss_info_list` for the image's own reader.
pub fn info_rows(bosses: &[Boss]) -> String {
    let row = |b: &Boss| {
        format!(
            "{{\"singularity_id\":{},\"quest_boss_id\":{},\"subdue_status\":{DEFEATED},\"subdue_start_time\":\"{OPEN}\",\"subdue_gauge_max\":100,\
             \"subdue_total_count\":100,\"subdue_total_count_update\":\"{OPEN}\"}}",
            b.singularity, b.id
        )
    };
    format!("[{}]", bosses.iter().map(row).collect::<Vec<_>>().join(","))
}
/// `quest_boss_progress_list`, the player's part in it. "final_clear" would close the last battle for good: it stays open.
pub fn progress_rows(bosses: &[Boss]) -> String {
    let row = |b: &Boss| format!("{{\"singularity_id\":{},\"quest_boss_id\":{},\"subdue_amount\":0,\"flag\":0,\"appearance_demo\":1,\"final_clear\":0}}", b.singularity, b.id);
    format!("[{}]", bosses.iter().map(row).collect::<Vec<_>>().join(","))
}
/// The results of the chapters, without those of the events.
pub fn results(mut records: Vec<Record>) -> Vec<Record> {
    records.retain(|r| (0..=LAST).contains(&r.singularity_id));
    records
}

/// The last chapter that the player has skipped.
pub fn skipped(store: &dyn Blobs) -> Result<Option<i32>> {
    let blob = match store.read(KEY, 64) {
        Ok(blob) => blob,
        Err(Status::Unavailable) => return Ok(None),
        Err(e) => return Err(e),
    };
    let body = unseal(&blob, MAGIC).filter(|b| b.len() == 4).ok_or(Status::Invalid)?;
    Some(get32(body, 0) as i32).filter(|n| (0..=LAST).contains(n)).map(Some).ok_or(Status::Invalid)
}
/// Only ever further.
pub fn skip(store: &dyn Blobs, singularity: i32) -> Result<()> {
    if !(0..=LAST).contains(&singularity) {
        return Err(Status::Invalid);
    }
    if skipped(store)?.is_some_and(|s| s >= singularity) {
        return Ok(());
    }
    store.write(KEY, &seal(MAGIC, &singularity.to_le_bytes()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;

    #[test]
    fn a_chapter_s_last_battle_is_found() {
        let text = |kind: &str, chapter: &str| format!("\u{feff} utf8-dos\r\n\r\nquest_id=000091\r\nsingular_point_id={chapter}\r\nquest_type={kind}\r\nquest_symbol=QST_BOSS_8014_bnn_mark_boss\r\n");
        assert_eq!(Boss::parse(text("BOSS_FINAL", "1").as_bytes()), Some(Boss { singularity: 1, id: 8014 }));
        for (kind, chapter) in [("BOSS_SUBDUE", "1"), ("MAIN", "1"), ("BOSS_FINAL", "8021"), ("BOSS_FINAL", "")] {
            assert_eq!(Boss::parse(text(kind, chapter).as_bytes()), None, "{kind} {chapter}");
        }
        let rows = info_rows(&[Boss { singularity: 1, id: 8014 }, Boss { singularity: 2, id: 8016 }]);
        assert!(rows.starts_with("[{\"singularity_id\":1,\"quest_boss_id\":8014,\"subdue_status\":2,") && rows.matches("},{").count() == 1);
        assert_eq!(progress_rows(&[]), "[]");
    }
    struct Store(RefCell<Option<Vec<u8>>>);
    impl Blobs for Store {
        fn read(&self, _: &CStr, _: usize) -> Result<Vec<u8>> {
            self.0.borrow().clone().ok_or(Status::Unavailable)
        }
        fn write(&self, _: &CStr, data: &[u8]) -> Result<()> {
            self.0.replace(Some(data.to_vec()));
            Ok(())
        }
    }
    #[test]
    fn a_skip_is_kept_and_never_goes_back() {
        let store = Store(RefCell::new(None));
        assert_eq!(skipped(&store), Ok(None));
        for (to, then) in [(4, 4), (2, 4), (6, 6)] {
            skip(&store, to).unwrap();
            assert_eq!(skipped(&store), Ok(Some(then)));
        }
        assert!(skip(&store, 9).is_err() && skip(&store, -1).is_err());
        store.0.replace(Some(b"FCHPnonsense".to_vec()));
        assert!(skipped(&store).is_err() && skip(&store, 7).is_err(), "a record that cannot be read is left alone");
    }
}
