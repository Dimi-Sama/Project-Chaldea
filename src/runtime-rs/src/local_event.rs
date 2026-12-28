//! Which past events the Terminal offers, from the game's own files (contract: `src/runtime/local_event.h`).
use crate::{Status, blob::Result};
use std::{cmp::Reverse, fmt::Write};

const MAX: usize = 64;
const POLICY_MAX: usize = 32;
const OPEN: &str = "2000-01-01T00:00:00+09:00";
const CLOSE: &str = "2099-12-31T23:59:59+09:00";

/// `fgo_event_descriptor`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Descriptor {
    pub event_id: i32,
    pub image_data_set_id: i32,
    pub shop_id: i32,
    pub singularity_id: i32,
    pub direct_quest_list: u8,
    pub zero: [u8; 3],
}
/// `fgo_event_quest`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Quest {
    pub quest_id: u32,
    pub singularity_id: i32,
    pub is_event: u8,
    pub zero: [u8; 3],
}
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Policy {
    All,
    Only(Vec<i32>),
}
impl Policy {
    pub fn parse(text: &[u8]) -> Result<Self> {
        match text {
            b"" | b"all" => return Ok(Self::All),
            b"off" | b"0" | b"none" => return Ok(Self::Only(Vec::new())),
            _ => {}
        }
        let (mut wanted, mut rest) = (Vec::new(), text);
        while !rest.is_empty() {
            let (value, after) = leading_number(rest).ok_or(Status::Invalid)?;
            if !(1..=99999).contains(&value) || wanted.len() >= POLICY_MAX {
                return Err(Status::Invalid);
            }
            wanted.push(value as i32);
            rest = match after {
                [b',', next @ ..] => next,
                [] => after,
                _ => return Err(Status::Invalid),
            };
        }
        Ok(Self::Only(wanted))
    }
    fn wants(&self, singularity: i32) -> bool {
        match self {
            Self::All => true,
            Self::Only(list) => list.contains(&singularity),
        }
    }
}

/// A decimal number as strtol reads it (blanks, sign, digits; too large = the limit), and what follows.
fn leading_number(text: &[u8]) -> Option<(i64, &[u8])> {
    let blanks = text.iter().take_while(|c| matches!(c, b' ' | 9..=13)).count();
    let (negative, digits) = match &text[blanks..] {
        [b'-', rest @ ..] => (true, rest),
        [b'+', rest @ ..] => (false, rest),
        rest => (false, rest),
    };
    let n = digits.iter().take_while(|c| c.is_ascii_digit()).count();
    let value = digits[..n].iter().fold(0i64, |v, c| v.saturating_mul(10).saturating_add(i64::from(c - b'0')));
    (n > 0).then_some((if negative { -value } else { value }, &digits[n..]))
}
/// A value that is one number and nothing else. As the C reader, it ends at a NUL, and nothing before one is 0.
fn whole_number(value: &[u8]) -> Option<i64> {
    if value.is_empty() || value.len() >= 32 {
        return None;
    }
    match value.split(|&c| c == 0).next() {
        Some([]) => Some(0),
        Some(text) => leading_number(text).filter(|(_, rest)| rest.is_empty()).map(|(n, _)| n),
        None => None,
    }
}

/// "QST_SING_8021" -> 8021.
pub fn singularity_of_set(set: &[u8]) -> Option<i32> {
    let digits = set.strip_prefix(b"QST_SING_").filter(|d| d.len() == 4 && d.iter().all(u8::is_ascii_digit))?;
    Some(digits.iter().fold(0, |v, c| v * 10 + i32::from(c - b'0')))
}

impl Quest {
    /// From a rom/single quest_prop text.
    pub fn parse(text: &[u8]) -> Option<Self> {
        let value = |key: &[u8]| text.split(|&c| c == b'\n').find_map(|line| line.strip_prefix(key)).map(|v| v.split(|&c| c == b'\r').next().unwrap_or_default());
        let quest_id = whole_number(value(b"quest_id=")?).filter(|n| (1..=0xff_ffff).contains(n))?;
        let singularity = whole_number(value(b"singular_point_id=")?).filter(|n| (0..=99999).contains(n))?;
        Some(Self { quest_id: quest_id as u32, singularity_id: singularity as i32, is_event: (value(b"quest_type=")? == b"EVENT").into(), zero: [0; 3] })
    }
    fn belongs_to(&self, singularity: i32) -> bool {
        self.is_event != 0 && self.singularity_id == singularity
    }
}

/// The held events with their number of quests, newest descriptor first; of a reissued event the newest one.
pub fn archive(descriptors: &[Descriptor], quests: &[Quest], policy: &Policy) -> Result<Vec<(Descriptor, u32)>> {
    let mut held: Vec<(Descriptor, u32)> = Vec::new();
    for d in descriptors {
        if d.singularity_id < 0 || d.direct_quest_list == 0 || d.image_data_set_id < 0 || !policy.wants(d.singularity_id) {
            continue;
        }
        let count = quests.iter().filter(|q| q.belongs_to(d.singularity_id)).count() as u32;
        if count == 0 {
            continue;
        }
        match held.iter().position(|h| h.0.singularity_id == d.singularity_id) {
            Some(i) if d.event_id > held[i].0.event_id => held[i] = (*d, count),
            Some(_) => {}
            None if held.len() >= MAX => return Err(Status::Invalid),
            None => held.push((*d, count)),
        }
    }
    held.sort_by_key(|h| Reverse(h.0.event_id));
    Ok(held)
}

/// `tlf_open_setting_list` for the image's own reader.
pub fn open_rows(events: &[Descriptor]) -> String {
    let mut o = String::from("[");
    for (i, e) in events.iter().enumerate() {
        let _ = write!(
            o,
            "{}{{\"tlf_open_id\":{},\"start_time\":\"{OPEN}\",\"acceptance_end_time\":\"{CLOSE}\",\"end_time\":\"{CLOSE}\",\"tlf_scenario_id\":-1,\
             \"singularity_id\":{},\"shop_id\":{},\"raid_battle_define_id_list\":[],\"tlf_point_item_info_list\":[],\"reward_tab_info_list\":[],\
             \"shop_exist\":0,\"coop_quest_group\":0,\"image_data_set_id\":{},\"tlf_guidance_id_list\":[],\"quest_boss_subdue_singularity_id\":-1,\
             \"terminal_disp_priority\":{},\"gw_open_rule\":0,\"player_skill_setting_id\":0,\"rental_party_setting_id\":-1,\"grail_war_id\":-1,\
             \"battle_score_id\":-1,\"score_ranking_info_list\":[],\"gw_start_time\":\"{OPEN}\",\"gw_end_time\":\"{CLOSE}\"}}",
            if i > 0 { "," } else { "" },
            e.event_id, e.singularity_id, e.shop_id, e.image_data_set_id, events.len() - i,
        );
    }
    o + "]"
}
/// `quest_force_setting_list` for the image's own reader.
pub fn force_rows(events: &[Descriptor], quests: &[Quest]) -> String {
    let held = quests.iter().filter(|q| events.iter().any(|e| q.belongs_to(e.singularity_id)));
    let rows: Vec<_> = held.map(|q| format!("{{\"quest_id\":{},\"quest_open\":\"{OPEN}\",\"quest_close\":\"{CLOSE}\"}}", q.quest_id)).collect();
    format!("[{}]", rows.join(","))
}

mod ffi {
    use super::*;
    use crate::blob::give_text;
    use std::{
        ffi::{CStr, c_char, c_int},
        slice,
    };

    /// `fgo_event_archive`.
    #[repr(C)]
    pub struct CArchive {
        count: u32,
        events: [Descriptor; MAX],
        quest_count: [u32; MAX],
    }
    impl CArchive {
        fn events(&self) -> &[Descriptor] {
            &self.events[..(self.count as usize).min(MAX)]
        }
    }
    /// `fgo_event_policy`.
    #[repr(C)]
    pub struct CPolicy {
        all: c_int,
        count: u32,
        singularity: [i32; POLICY_MAX],
    }

    /// # Safety
    /// `p` is null or a C string.
    unsafe fn text<'a>(p: *const c_char) -> &'a [u8] {
        // SAFETY: the caller's promise.
        if p.is_null() { &[] } else { unsafe { CStr::from_ptr(p) }.to_bytes() }
    }
    /// The list of a pointer and its count; None when null with a count.
    ///
    /// # Safety
    /// `p` is null or readable for `count` values.
    unsafe fn list<'a, T>(p: *const T, count: u32) -> Option<&'a [T]> {
        match (p.is_null(), count) {
            (_, 0) => Some(&[]),
            (true, _) => None,
            // SAFETY: the caller's promise.
            _ => Some(unsafe { slice::from_raw_parts(p, count as usize) }),
        }
    }

    /// # Safety
    /// `p` is null or a C string, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_policy_parse(p: *const c_char, out: *mut CPolicy) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        let policy = Policy::parse(unsafe { text(p) });
        let mut c = CPolicy { all: 0, count: 0, singularity: [0; POLICY_MAX] };
        match &policy {
            Ok(Policy::All) => c.all = 1,
            Ok(Policy::Only(wanted)) => {
                c.count = wanted.len() as u32;
                c.singularity[..wanted.len()].copy_from_slice(wanted);
            }
            Err(_) => {}
        }
        // SAFETY: the caller's promise.
        unsafe { out.write(c) };
        policy.map(|_| ()).into()
    }
    /// # Safety
    /// `set` is null or a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_singularity_of_set(set: *const c_char) -> i32 {
        // SAFETY: the caller's promise.
        singularity_of_set(unsafe { text(set) }).unwrap_or(-1)
    }
    /// # Safety
    /// `p` is null or readable for `bytes`, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_parse_quest_prop(p: *const u8, bytes: usize, out: *mut Quest) -> c_int {
        if p.is_null() || out.is_null() {
            return 0;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let quest = Quest::parse(slice::from_raw_parts(p, bytes));
            out.write(quest.unwrap_or_default());
            quest.is_some().into()
        }
    }
    /// # Safety
    /// Lists are null or readable for their count, `policy` null or readable, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_archive_build(d: *const Descriptor, nd: u32, q: *const Quest, nq: u32, policy: *const CPolicy, out: *mut CArchive) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), Some(q), Some(p), false) = (list(d, nd), list(q, nq), policy.as_ref(), out.is_null()) else { return Status::Invalid };
            let policy = if p.all != 0 { Policy::All } else { Policy::Only(p.singularity[..(p.count as usize).min(POLICY_MAX)].to_vec()) };
            let mut c = CArchive { count: 0, events: [Descriptor::default(); MAX], quest_count: [0; MAX] };
            let held = archive(d, q, &policy);
            for (i, (event, count)) in held.iter().flatten().enumerate() {
                (c.events[i], c.quest_count[i], c.count) = (*event, *count, i as u32 + 1);
            }
            out.write(c);
            held.map(|_| ()).into()
        }
    }
    /// # Safety
    /// `a` is null or readable, `out` null or writable for `capacity` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_open_rows_json(a: *const CArchive, out: *mut c_char, capacity: u32) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            match a.as_ref() {
                Some(a) if !out.is_null() => give_text(&open_rows(a.events()), out, capacity),
                _ => 0,
            }
        }
    }
    /// # Safety
    /// As `fgo_event_open_rows_json`; `q` is null or readable for `nq` quests.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_event_force_rows_json(a: *const CArchive, q: *const Quest, nq: u32, out: *mut c_char, capacity: u32) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            match (a.as_ref(), list(q, nq)) {
                (Some(a), Some(q)) if !out.is_null() => give_text(&force_rows(a.events(), q), out, capacity),
                _ => 0,
            }
        }
    }
}
