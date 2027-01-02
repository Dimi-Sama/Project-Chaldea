//! Quest results as the original client computed them, kept per Master (contract: `src/runtime/local_quest.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get16, get32, seal, unseal},
};
use std::{ffi::CStr, fmt::Write};

pub const KEY: &CStr = c"quest.local";
const MAX: usize = 1000;
const RECORD: usize = 33;
const BLOB_MAX: usize = 4 + 4 + 2 + RECORD * MAX + 4;
const MAGIC: &[u8; 4] = b"FQST";

/// `fgo_quest_record`. The flags are 0 or 1.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Record {
    pub singularity_id: i32,
    pub quest_id: u32,
    pub is_opened: u8,
    pub is_mission_all_clear: u8,
    pub is_qp_appear: u8,
    pub is_get_first_clear_reward: u8,
    pub best_result: i16,
    pub now_mission_no: i16,
    pub quest_clear_for_mission: i32,
    pub clear_time: i32,
    pub result_rank: i32,
    pub best_clear_time: i32,
    pub best_result_rank: i32,
}
impl Record {
    fn flags(&self) -> [u8; 4] {
        [self.is_opened, self.is_mission_all_clear, self.is_qp_appear, self.is_get_first_clear_reward]
    }
    fn valid(&self) -> bool {
        self.quest_id >= 1 && self.flags().iter().all(|&f| f <= 1) && self.best_result >= -1
    }
    fn write(&self, b: &mut Vec<u8>) {
        b.extend(self.singularity_id.to_le_bytes());
        b.extend(self.quest_id.to_le_bytes());
        b.push(self.flags().iter().rev().fold(0, |bits, f| bits << 1 | f));
        b.extend(self.best_result.to_le_bytes());
        b.extend(self.now_mission_no.to_le_bytes());
        for n in [self.quest_clear_for_mission, self.clear_time, self.result_rank, self.best_clear_time, self.best_result_rank] {
            b.extend(n.to_le_bytes());
        }
    }
    fn read(b: &[u8]) -> Option<Self> {
        let (flag, number) = (|bit: u8| b[8] >> bit & 1, |at| get32(b, at) as i32);
        (b[8] & 0xf0 == 0).then(|| Self {
            singularity_id: number(0),
            quest_id: get32(b, 4),
            is_opened: flag(0),
            is_mission_all_clear: flag(1),
            is_qp_appear: flag(2),
            is_get_first_clear_reward: flag(3),
            best_result: get16(b, 9) as i16,
            now_mission_no: get16(b, 11) as i16,
            quest_clear_for_mission: number(13),
            clear_time: number(17),
            result_rank: number(21),
            best_clear_time: number(25),
            best_result_rank: number(29),
        })
    }
}

/// Valid records only, sorted by quest id without doubles.
fn ordered(records: &[Record]) -> bool {
    records.len() <= MAX && records.iter().all(Record::valid) && records.is_sorted_by(|a, b| a.quest_id < b.quest_id)
}
pub fn encode(records: &[Record]) -> Result<Vec<u8>> {
    if !ordered(records) {
        return Err(Status::Invalid);
    }
    let mut b = (records.len() as u16).to_le_bytes().to_vec();
    records.iter().for_each(|r| r.write(&mut b));
    Ok(seal(MAGIC, &b))
}
pub fn decode(blob: &[u8]) -> Result<Vec<Record>> {
    let read = || {
        let (count, records) = unseal(blob, MAGIC)?.split_at_checked(2)?;
        if records.len() != RECORD * usize::from(get16(count, 0)) {
            return None;
        }
        records.as_chunks::<RECORD>().0.iter().map(|r| Record::read(r)).collect::<Option<Vec<_>>>().filter(|r| ordered(r))
    };
    read().ok_or(Status::Invalid)
}
/// Never written = no result yet.
pub fn load(store: &dyn Blobs) -> Result<Vec<Record>> {
    match store.read(KEY, BLOB_MAX + 1) {
        Ok(blob) => decode(&blob),
        Err(Status::Unavailable) => Ok(Vec::new()),
        Err(e) => Err(e),
    }
}
/// Replaces or adds the given results in one write, all or none.
pub fn put(store: &dyn Blobs, new: &[Record]) -> Result<()> {
    let double = |(i, r): (usize, &Record)| new[..i].iter().any(|o| o.quest_id == r.quest_id);
    if new.is_empty() || new.len() > MAX || !new.iter().all(Record::valid) || new.iter().enumerate().any(double) {
        return Err(Status::Invalid);
    }
    let mut records = load(store)?;
    for r in new {
        match records.binary_search_by_key(&r.quest_id, |o| o.quest_id) {
            Ok(at) => records[at] = *r,
            Err(at) => records.insert(at, *r),
        }
    }
    store.write(KEY, &encode(&records)?)
}
/// The answer list for the image's own reader: every member it requires, the lists empty.
pub fn json(records: &[Record]) -> String {
    let mut o = String::from("[");
    for (i, r) in records.iter().enumerate() {
        let [opened, all_clear, qp, first_clear] = r.flags().map(|f| f != 0);
        let _ = write!(
            o,
            "{}{{\"exp_mtrl_appear_list\":[],\"cmn_mtrl_appear_list\":[],\"ascnsn_mtrl_appear_list\":[],\"skl_mtrl_appear_list\":[],\
             \"singularity_id\":{},\"quest_id\":{},\"is_opened\":{opened},\"best_result\":{},\"is_mission_all_clear\":{all_clear},\"now_mission_no\":{},\
             \"time_for_sync\":\"2000-01-01T00:00:00+09:00\",\"is_qp_appear\":{qp},\"is_get_first_clear_reward\":{first_clear},\"fxd_prntng_tckt_appear_list\":[],\
             \"quest_clear_for_mission\":{},\"best_clear_time\":{},\"best_result_rank\":{}}}",
            if i > 0 { "," } else { "" },
            r.singularity_id, r.quest_id, r.best_result, r.now_mission_no, r.quest_clear_for_mission, r.best_clear_time, r.best_result_rank,
        );
    }
    o + "]"
}

mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, give, give_text};
    use std::{
        ffi::{c_char, c_int},
        slice,
    };

    /// `fgo_local_quest`.
    #[repr(C)]
    pub struct Quests {
        count: u16,
        records: [Record; MAX],
    }
    impl Quests {
        fn records(&self) -> Option<&[Record]> {
            self.records.get(..self.count.into())
        }
        /// # Safety
        /// `out` is writable.
        unsafe fn put(records: &[Record], out: *mut Self) {
            // SAFETY: zero is a valid value of every field, and `load` and `decode` never give more than MAX records.
            unsafe {
                out.write_bytes(0, 1);
                (*out).count = records.len() as u16;
                (&mut (*out).records)[..records.len()].copy_from_slice(records);
            }
        }
    }

    /// # Safety
    /// `q` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_valid(q: *const Quests) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { q.as_ref() }.and_then(Quests::records).is_some_and(ordered).into()
    }
    /// # Safety
    /// `q` is null or readable, `out` null or writable for `capacity` bytes, `bytes` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_encode(q: *const Quests, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match q.as_ref().and_then(Quests::records) {
                Some(r) if !out.is_null() && !bytes.is_null() => encode(r).and_then(|b| give(&b, out, capacity, bytes)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `blob` is null or readable for `bytes`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_decode(blob: *const u8, bytes: u64, out: *mut Quests) -> Status {
        if blob.is_null() || out.is_null() || bytes > BLOB_MAX as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { decode(slice::from_raw_parts(blob, bytes as usize)).map(|r| Quests::put(&r, out)).into() }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_load(s: *const ArcadeStorage, out: *mut Quests) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if !out.is_null() => load(s).map(|r| Quests::put(&r, out)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `records` null or readable for `count` records.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_put(s: *const ArcadeStorage, records: *const Record, count: u32) -> Status {
        // SAFETY: the caller's promise; no more than a full store is looked at.
        unsafe {
            match s.as_ref() {
                Some(s) if s.read.is_some() && s.write.is_some() && !records.is_null() && count as usize <= MAX => put(s, slice::from_raw_parts(records, count as usize)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `q` is null or readable, `out` null or writable for `capacity` records.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_of(q: *const Quests, singularity_id: i32, out: *mut Record, capacity: u32) -> u32 {
        // SAFETY: the caller's promise.
        let records = unsafe { q.as_ref() }.and_then(Quests::records).unwrap_or_default();
        let mut n = 0;
        for r in records.iter().filter(|r| r.singularity_id == singularity_id) {
            if !out.is_null() && n < capacity {
                // SAFETY: below the capacity.
                unsafe { out.add(n as usize).write(*r) };
            }
            n += 1;
        }
        n
    }
    /// # Safety
    /// `records` is null or readable for `count` records, `out` null or writable for `capacity` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_quest_json(records: *const Record, count: u32, out: *mut c_char, capacity: u32) -> u32 {
        if out.is_null() || (count != 0 && records.is_null()) {
            return 0;
        }
        // SAFETY: the caller's promise.
        unsafe { give_text(&json(if count == 0 { &[] } else { slice::from_raw_parts(records, count as usize) }), out, capacity) }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn max_quests_round_trip_and_fits_profile_store() {
        assert_eq!(MAX, 1000);
        assert_eq!(BLOB_MAX, 33014);
        assert!(BLOB_MAX < 65536);
        let records: Vec<_> = (1..=MAX as u32)
            .map(|id| Record { singularity_id: (id % 9) as i32, quest_id: id, is_opened: 1, best_result: 0, ..Record::default() })
            .collect();
        let blob = encode(&records).expect("encode 1000 quests");
        assert_eq!(blob.len(), BLOB_MAX);
        assert_eq!(decode(&blob), Ok(records));
        let mut too_many = decode(&blob).unwrap();
        too_many.push(Record { quest_id: MAX as u32 + 1, is_opened: 1, best_result: -1, ..Record::default() });
        assert_eq!(encode(&too_many), Err(Status::Invalid));
    }
}
