//! The game's own table of cards, read from the player's installation: `arms_mst_trc.bin`, lines of `trc.<row>.<field>=<value>`,
//! in the archive `rom/mst_data/arms_mst_trc.farc`. Nothing of it is kept in this project.
use crate::local_summon::Entry;
use std::{collections::BTreeMap, io::Read};

/// Where the archive is in the game's folder.
pub const PATH: &std::ffi::CStr = c"rom/mst_data/arms_mst_trc.farc";
pub const MOST_BYTES: usize = 16 << 20;
const TABLE: &[u8] = b"arms_mst_trc.bin";
const ZSTD: u32 = 0xfd2f_b528;
/// Flags of a file in the archive: made of chunks, whose sizes come first; zstd.
const CHUNKS: u32 = 0x10;
const PACKED: u32 = 0x20;
/// The same with gzip, as the older pictures of cards are.
const GZIP: u32 = 0x02;
const GZIP_MAGIC: [u8; 3] = [0x1f, 0x8b, 8];

fn big(data: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_be_bytes(data.get(at..at.checked_add(4)?)?.try_into().ok()?))
}
fn little(data: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(data.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

/// What a gzip member holds.
fn gunzip(member: &[u8], most: usize) -> Option<Vec<u8>> {
    const NAME: u8 = 8;
    let body = member.get(10..)?;
    let body = match member[3] {
        0 => body,
        NAME => &body[body.iter().position(|&b| b == 0)? + 1..],
        _ => return None,
    };
    miniz_oxide::inflate::decompress_to_vec_with_limit(body, most).ok()
}

/// One file of a FARC archive: stored, or in chunks of zstd, as the game's 11.51 tables are, or of gzip.
pub fn unpack(archive: &[u8], wanted: &[u8]) -> Option<Vec<u8>> {
    if !archive.starts_with(b"FARC") && !archive.starts_with(b"FARc") {
        return None;
    }
    let mut at = 32;
    for _ in 0..big(archive, 24)? {
        let name = archive.get(at..)?.split(|&b| b == 0).next()?;
        at += name.len() + 1;
        let (from, packed, bytes, flags) = (big(archive, at)? as usize, big(archive, at + 4)? as usize, big(archive, at + 8)?, big(archive, at + 12)?);
        at += 16;
        if name != wanted {
            continue;
        }
        if flags == 0 {
            return archive.get(from..from.checked_add(packed)?).map(<[u8]>::to_vec);
        }
        if flags != CHUNKS | PACKED && flags != CHUNKS | GZIP {
            return None;
        }
        let gzip = flags & GZIP != 0;
        /* a number, the size of each chunk, then the chunks */
        let mut chunk = from.checked_add(4)?;
        let mut sizes = Vec::new();
        while if gzip { archive.get(chunk..chunk + 3)? != GZIP_MAGIC } else { little(archive, chunk)? != ZSTD } {
            sizes.push(little(archive, chunk)? as usize);
            chunk += 4;
        }
        let mut out = Vec::new();
        for size in sizes {
            let end = chunk.checked_add(size)?;
            if gzip {
                out.extend(gunzip(archive.get(chunk..end)?, MOST_BYTES - out.len())?);
                chunk = end;
                continue;
            }
            let decoder = ruzstd::decoding::StreamingDecoder::new(archive.get(chunk..end)?).ok()?;
            decoder.take((MOST_BYTES + 1 - out.len()) as u64).read_to_end(&mut out).ok()?;
            if out.len() > MOST_BYTES {
                return None;
            }
            chunk = end;
        }
        return (out.len() == bytes as usize).then_some(out);
    }
    None
}

/// The first card of every Servant: a Servant's (type 1), before any ascension (limit 0), the plain print (holo 0). By number.
pub fn base_servants(table: &[u8]) -> Vec<Entry> {
    const FIELDS: [&str; 5] = ["trading_card_id", "trc_type_unique_id", "trc_type_id", "limit_count", "holo_type_id"];
    let mut rows = BTreeMap::<u32, [Option<u16>; 5]>::new();
    for line in table.split(|&b| b == b'\n') {
        let Some((key, value)) = std::str::from_utf8(line).ok().and_then(|line| line.trim_end().split_once('=')) else { continue };
        let Some((row, field)) = key.strip_prefix("trc.").and_then(|key| key.split_once('.')) else { continue };
        if let (Ok(row), Some(field)) = (row.parse(), FIELDS.iter().position(|&f| f == field)) {
            rows.entry(row).or_default()[field] = value.parse().ok();
        }
    }
    let base = rows.into_values().filter_map(|row| match row {
        [Some(trading_card_id), Some(unique_id), Some(1), Some(0), Some(0)] => Some(Entry { trading_card_id, unique_id }),
        _ => None,
    });
    let mut base: Vec<_> = base.collect();
    base.sort_by_key(|e| e.trading_card_id);
    base
}
/// The same, from the archive.
pub fn read(archive: &[u8]) -> Option<Vec<Entry>> {
    unpack(archive, TABLE).map(|table| base_servants(&table))
}

/// One printed card of the table.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Print {
    pub number: u16,
    /// 1: a Servant's; 2: a Craft Essence.
    pub kind: u16,
    /// Which Servant, or which Craft Essence.
    pub id: u16,
    pub limit: u16,
    /// With a foil.
    pub holo: u16,
    /// In the language of the table.
    pub name: String,
}
/// Every card of the table, by its number.
pub fn prints(table: &[u8]) -> BTreeMap<u16, Print> {
    let mut rows = BTreeMap::<u32, Print>::new();
    for line in table.split(|&b| b == b'\n') {
        let Some((key, value)) = std::str::from_utf8(line).ok().and_then(|line| line.trim_end().split_once('=')) else { continue };
        let Some((row, field)) = key.strip_prefix("trc.").and_then(|key| key.split_once('.')) else { continue };
        let Ok(row) = row.parse() else { continue };
        let print = rows.entry(row).or_default();
        let number = value.parse().unwrap_or(0);
        match field {
            "trading_card_id" => print.number = number,
            "trc_type_id" => print.kind = number,
            "trc_type_unique_id" => print.id = number,
            "limit_count" => print.limit = number,
            "holo_type_id" => print.holo = number,
            "disp_name" => print.name = value.into(),
            _ => {}
        }
    }
    rows.into_values().filter(|p| p.number != 0 && matches!(p.kind, 1 | 2)).map(|p| (p.number, p)).collect()
}
/// The same, from the archive.
pub fn read_prints(archive: &[u8]) -> Option<BTreeMap<u16, Print>> {
    unpack(archive, TABLE).map(|table| prints(&table))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A zstd frame that stores up to 255 bytes as they are.
    fn frame(data: &[u8]) -> Vec<u8> {
        let block = (data.len() as u32) << 3 | 1;
        [&ZSTD.to_le_bytes()[..], &[0x20, data.len() as u8], &block.to_le_bytes()[..3], data].concat()
    }
    fn archive(name: &[u8], data: &[u8], chunks: usize) -> Vec<u8> {
        let frames: Vec<_> = data.chunks(chunks).map(frame).collect();
        let sizes = frames.iter().flat_map(|f| (f.len() as u32).to_le_bytes());
        let body = [vec![0; 4], sizes.collect(), frames.concat()].concat();
        let from = 32 + name.len() + 1 + 16;
        let head = [0u32, 0x40, 0, 16, 1, 1, 0].map(u32::to_be_bytes).concat();
        let entry = [from as u32, body.len() as u32, data.len() as u32, CHUNKS | PACKED].map(u32::to_be_bytes).concat();
        [&b"FARC"[..], &head, name, &[0], &entry, &body].concat()
    }
    const ROWS: &[u8] = b"# made up\ntrc.0.trading_card_id=900\ntrc.0.trc_type_unique_id=7\ntrc.0.trc_type_id=1\ntrc.0.limit_count=0\ntrc.0.holo_type_id=0\n\
trc.1.trading_card_id=20\r\ntrc.1.trc_type_unique_id=8\r\ntrc.1.trc_type_id=1\r\ntrc.1.limit_count=0\r\ntrc.1.holo_type_id=0\r\n\
trc.2.trading_card_id=21\ntrc.2.trc_type_unique_id=8\ntrc.2.trc_type_id=1\ntrc.2.limit_count=1\ntrc.2.holo_type_id=0\n\
trc.3.trading_card_id=22\ntrc.3.trc_type_unique_id=8\ntrc.3.trc_type_id=2\ntrc.3.limit_count=0\ntrc.3.holo_type_id=0\ntrc.4.trading_card_id=23\n";

    #[test]
    fn the_base_cards_of_an_archive() {
        let cards = read(&archive(TABLE, ROWS, 100)).unwrap();
        assert_eq!(cards.iter().map(|e| (e.trading_card_id, e.unique_id)).collect::<Vec<_>>(), [(20, 8), (900, 7)]);
        assert!(read(&archive(b"other.bin", ROWS, 100)).is_none());
    }
    #[test]
    fn every_print_and_gzip() {
        let all = prints(ROWS);
        assert_eq!(all.keys().copied().collect::<Vec<_>>(), [20, 21, 22, 900]);
        assert_eq!(all[&22], Print { number: 22, kind: 2, id: 8, ..Print::default() });
        let member = [&[0x1f, 0x8b, 8, 8, 0, 0, 0, 0, 0, 0xff][..], b"00\0", &[1, 3, 0, !3, !0], b"abc", &[0; 8]].concat();
        let body = [&[0; 4][..], &(member.len() as u32).to_le_bytes(), &member].concat();
        let entry = [32 + 2 + 16, body.len() as u32, 3, CHUNKS | GZIP].map(u32::to_be_bytes).concat();
        let head = [0u32, 0, 0, 0, 0, 1, 0].map(|n| n.to_be_bytes()).concat();
        let mut file = [&b"FARC"[..], &head, b"a\0", &entry, &body].concat();
        file[24..28].copy_from_slice(&1u32.to_be_bytes());
        assert_eq!(unpack(&file, b"a").as_deref(), Some(&b"abc"[..]));
        for cut in 0..file.len() - 8 {
            assert!(unpack(&file[..cut], b"a").is_none(), "{cut}");
        }
    }
    #[test]
    fn damaged_archives_are_refused_or_read() {
        let good = archive(TABLE, ROWS, 100);
        for cut in 0..good.len() {
            assert!(read(&good[..cut]).is_none(), "{cut}");
        }
        for at in 0..good.len() {
            for change in [0x01, 0x80, 0xff] {
                let mut bad = good.clone();
                bad[at] ^= change;
                let _ = read(&bad);
            }
        }
    }
    /// With a player's own game: `FGO_TEST_ROM=<App/rom>`, `FGO_TEST_CARDS=<a file: number, Servant on each line>`.
    #[test]
    fn a_real_table() {
        let (Ok(rom), Ok(expected)) = (std::env::var("FGO_TEST_ROM"), std::env::var("FGO_TEST_CARDS")) else { return };
        let cards = read(&std::fs::read(format!("{rom}/mst_data/arms_mst_trc.farc")).unwrap()).unwrap();
        let cards: Vec<_> = cards.iter().map(|e| format!("{} {}", e.trading_card_id, e.unique_id)).collect();
        assert_eq!(cards, std::fs::read_to_string(expected).unwrap().lines().collect::<Vec<_>>());
    }
}
