//! The save file format: every record in two generations, so an interrupted write never loses the older one
//! (contract: `src/runtime/arcade_storage.h`).
use crate::{
    Status,
    blob::{Blobs, KEY_BYTES, Result, get32, get64},
};
use std::{
    cell::Cell,
    ffi::{CStr, CString},
};

const HEADER: usize = 56;
const CRC_AT: usize = 44;
const MAGIC: &[u8; 8] = b"FGOBLOB1";
const VERSION: u32 = 1;
/// With the NUL.
const PROFILE_BYTES: usize = 32;
const FILE_LIMIT: u64 = 16 * 1024 * 1024;

/// Reads and durably replaces whole files, by the names made here.
pub trait Host {
    /// Missing: `Status::Unavailable`. The result is never longer than `capacity`.
    fn read_file(&self, relative: &CStr, capacity: usize) -> Result<Vec<u8>>;
    fn replace_durable(&self, relative: &CStr, data: &[u8]) -> Result<()>;
}

/// `fgo_arcade_durable_stats`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Stats {
    pub reads: u64,
    pub writes: u64,
    pub committed: u64,
    pub missing: u64,
    pub recovered: u64,
    pub invalid_slots: u64,
    pub host_errors: u64,
    pub latest_sequence: u64,
}

pub struct Durable {
    host: Box<dyn Host>,
    profile: String,
    schema: u32,
    /// Largest payload, and largest file with it.
    limit: u64,
    file_limit: u64,
    busy: Cell<bool>,
    stats: Cell<Stats>,
}

enum Slot {
    Missing,
    Corrupt,
    Valid { file: Vec<u8>, sequence: u64, payload_at: usize },
}
impl Slot {
    fn sequence(&self) -> Option<u64> {
        if let Self::Valid { sequence, .. } = self { Some(*sequence) } else { None }
    }
}

fn plain_name(name: &[u8], capacity: usize) -> bool {
    !name.is_empty() && name.len() < capacity && name.iter().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'.' | b'_' | b'-'))
}

const CRC_TABLE: [u32; 256] = {
    let mut table = [0; 256];
    let mut i = 0;
    while i < 256 {
        let (mut c, mut bit) = (i as u32, 0);
        while bit < 8 {
            c = (c >> 1) ^ (0xedb8_8320 & (c & 1).wrapping_neg());
            bit += 1;
        }
        table[i] = c;
        i += 1;
    }
    table
};
/// CRC-32 of the record with its own four bytes as zero. Finds accidental damage, not intent.
fn checksum(record: &[u8]) -> u32 {
    let parts = [&record[..CRC_AT], &[0; 4], &record[CRC_AT + 4..]];
    !parts.into_iter().flatten().fold(u32::MAX, |c, &b| (c >> 8) ^ CRC_TABLE[usize::from(c as u8 ^ b)])
}

/// Marks the storage as in use, so that a host callback cannot come back into it.
struct Busy<'a>(&'a Cell<bool>);
impl Drop for Busy<'_> {
    fn drop(&mut self) {
        self.0.set(false);
    }
}

impl Durable {
    /// `max_blob_bytes` 0 = the largest a file can hold.
    pub fn new(host: Box<dyn Host>, profile: &[u8], schema: u32, max_blob_bytes: u64) -> Result<Self> {
        let maximum = FILE_LIMIT - (HEADER + (PROFILE_BYTES - 1) + (KEY_BYTES - 1)) as u64;
        let limit = if max_blob_bytes == 0 { maximum } else { max_blob_bytes };
        if schema == 0 || !plain_name(profile, PROFILE_BYTES) || profile == b"." || profile == b".." || limit > maximum {
            return Err(Status::Invalid);
        }
        let file_limit = (HEADER + profile.len() + KEY_BYTES - 1) as u64 + limit;
        let profile = profile.iter().map(|&c| c as char).collect();
        Ok(Self { host, profile, schema, limit, file_limit, busy: Cell::new(false), stats: Cell::default() })
    }
    /// None while a read or write is running.
    pub fn stats(&self) -> Option<Stats> {
        (!self.busy.get()).then(|| self.stats.get())
    }
    fn count(&self, change: impl FnOnce(&mut Stats)) {
        let mut s = self.stats.get();
        change(&mut s);
        self.stats.set(s);
    }
    fn enter(&self) -> Result<Busy<'_>> {
        if self.busy.replace(true) { Err(Status::Invalid) } else { Ok(Busy(&self.busy)) }
    }
    fn path(&self, key: &str, index: usize) -> CString {
        CString::new(format!("arcade/{}/blob.{key}.{index}.fgs", self.profile)).expect("plain names hold no NUL")
    }

    /// A record that verifies but has another format, schema or name is from another program: an error, never permission
    /// to replace it. Only damaged bytes let the other generation take over.
    fn decode(&self, key: &str, file: Vec<u8>) -> Result<Slot> {
        if file.len() < HEADER || get32(&file, CRC_AT) != checksum(&file) {
            return Ok(Slot::Corrupt);
        }
        if file[..8] != *MAGIC || get32(&file, 12) != HEADER as u32 || get32(&file, 8) != VERSION || get32(&file, 40) != self.schema || get64(&file, 48) != 0 {
            return Err(Status::Invalid);
        }
        let (key_bytes, profile_bytes) = (get32(&file, 32) as usize, get32(&file, 36) as usize);
        let (payload, sequence) = (get64(&file, 24), get64(&file, 16));
        if !(1..KEY_BYTES).contains(&key_bytes)
            || !(1..PROFILE_BYTES).contains(&profile_bytes)
            || sequence == 0
            || payload > self.limit
            || (HEADER + key_bytes + profile_bytes) as u64 + payload != file.len() as u64
        {
            return Ok(Slot::Corrupt);
        }
        let (profile, rest) = file[HEADER..].split_at(profile_bytes);
        if profile != self.profile.as_bytes() || &rest[..key_bytes] != key.as_bytes() {
            return Err(Status::Invalid);
        }
        Ok(Slot::Valid { sequence, payload_at: HEADER + profile_bytes + key_bytes, file })
    }

    /// Both generations, verified, and which one is current; None when neither was ever written.
    fn load(&self, key: &str) -> Result<([Slot; 2], Option<usize>)> {
        let read = |index| match self.host.read_file(&self.path(key, index), self.file_limit as usize) {
            Err(Status::Unavailable) => Ok(Slot::Missing),
            Err(e) => {
                self.count(|s| s.host_errors += 1);
                Err(e)
            }
            Ok(file) => {
                let slot = self.decode(key, file)?;
                if matches!(slot, Slot::Corrupt) {
                    self.count(|s| s.invalid_slots += 1);
                }
                Ok(slot)
            }
        };
        let slots = [read(0)?, read(1)?];
        let selected = match (&slots[0], &slots[1]) {
            (Slot::Missing, Slot::Missing) => return Ok((slots, None)),
            /* the same generation twice is right only for the very same record */
            (Slot::Valid { sequence: a, file: x, .. }, Slot::Valid { sequence: b, file: y, .. }) if a == b && x != y => return Err(Status::IoError),
            (a, b) => match (a.sequence(), b.sequence()) {
                (None, None) => return Err(Status::IoError),
                (a, b) => usize::from(b > a),
            },
        };
        self.count(|s| {
            s.recovered += u64::from(matches!(slots[1 - selected], Slot::Corrupt));
            s.latest_sequence = slots[selected].sequence().unwrap_or(0);
        });
        Ok((slots, Some(selected)))
    }
}

fn plain_key(key: &CStr) -> Result<&str> {
    key.to_str().ok().filter(|k| plain_name(k.as_bytes(), KEY_BYTES)).ok_or(Status::Invalid)
}
impl Blobs for Durable {
    fn read(&self, key: &CStr, capacity: usize) -> Result<Vec<u8>> {
        let key = plain_key(key)?;
        let _busy = self.enter()?;
        self.count(|s| s.reads += 1);
        let (slots, selected) = self.load(key)?;
        let Some(selected) = selected else {
            self.count(|s| s.missing += 1);
            return Err(Status::Unavailable);
        };
        match slots.into_iter().nth(selected) {
            Some(Slot::Valid { mut file, payload_at, .. }) if file.len() - payload_at <= capacity => Ok(file.split_off(payload_at)),
            _ => Err(Status::Invalid),
        }
    }
    fn write(&self, key: &CStr, data: &[u8]) -> Result<()> {
        let key = plain_key(key)?;
        if data.len() as u64 > self.limit {
            return Err(Status::Invalid);
        }
        let _busy = self.enter()?;
        self.count(|s| s.writes += 1);
        let (slots, selected) = self.load(key)?;
        let previous = selected.and_then(|i| slots[i].sequence()).unwrap_or(0);
        let sequence = previous.checked_add(1).ok_or(Status::Unavailable)?;
        /* the older generation is replaced, the current one stays until the new one is on disk */
        let destination = selected.map_or(0, |i| 1 - i);
        let mut record = Vec::with_capacity(HEADER + self.profile.len() + key.len() + data.len());
        record.extend(MAGIC);
        record.extend(VERSION.to_le_bytes());
        record.extend((HEADER as u32).to_le_bytes());
        record.extend(sequence.to_le_bytes());
        record.extend((data.len() as u64).to_le_bytes());
        record.extend((key.len() as u32).to_le_bytes());
        record.extend((self.profile.len() as u32).to_le_bytes());
        record.extend(self.schema.to_le_bytes());
        record.resize(HEADER, 0);
        record.extend(self.profile.as_bytes());
        record.extend(key.as_bytes());
        record.extend(data);
        let crc = checksum(&record);
        record[CRC_AT..CRC_AT + 4].copy_from_slice(&crc.to_le_bytes());
        let result = self.host.replace_durable(&self.path(key, destination), &record);
        self.count(|s| match result {
            Ok(()) => (s.committed, s.latest_sequence) = (s.committed + 1, sequence),
            Err(_) => s.host_errors += 1,
        });
        result
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, bounded};
    use std::{
        ffi::{c_char, c_void},
        ptr::null_mut,
        slice,
    };

    /// `fgo_arcade_durable_host`.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct CHost {
        pub(crate) interface_version: u32,
        pub(crate) user: *mut c_void,
        pub(crate) read_file: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut c_void, u64, *mut u64) -> u32>,
        pub(crate) replace_durable: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *const c_void, u64) -> u32>,
    }
    /// `fgo_arcade_durable_desc`.
    #[repr(C)]
    pub struct Desc {
        pub(crate) interface_version: u32,
        pub(crate) payload_schema: u32,
        pub(crate) profile: *const c_char,
        pub(crate) max_blob_bytes: u64,
        pub(crate) host: CHost,
    }
    impl Host for CHost {
        fn read_file(&self, relative: &CStr, capacity: usize) -> Result<Vec<u8>> {
            let read = self.read_file.ok_or(Status::Unavailable)?;
            let (mut data, mut bytes) = (vec![0; capacity], 0);
            // SAFETY: the header's contract for the callback; the buffer holds `capacity` bytes.
            Status::check(unsafe { read(self.user, relative.as_ptr(), data.as_mut_ptr().cast(), capacity as u64, &mut bytes) })?;
            if bytes > capacity as u64 {
                return Err(Status::IoError);
            }
            data.truncate(bytes as usize);
            Ok(data)
        }
        fn replace_durable(&self, relative: &CStr, data: &[u8]) -> Result<()> {
            let replace = self.replace_durable.ok_or(Status::Unavailable)?;
            // SAFETY: as above.
            Status::check(unsafe { replace(self.user, relative.as_ptr(), data.as_ptr().cast(), data.len() as u64) })
        }
    }

    /// The C interface of `storage`, valid as long as it lives at this address.
    pub fn interface(storage: &Durable) -> ArcadeStorage {
        ArcadeStorage { user: std::ptr::from_ref(storage).cast_mut().cast(), read: Some(read_blob), write: Some(write_blob) }
    }
    unsafe extern "C" fn read_blob(user: *mut c_void, key: *const c_char, out: *mut c_void, capacity: u64, bytes: *mut u64) -> u32 {
        // SAFETY: `user` is the storage `interface` was made from; the other pointers follow fgo_arcade_storage.
        let result = unsafe {
            match (user.cast::<Durable>().as_ref(), bounded(key, KEY_BYTES)) {
                (Some(s), Some(key)) if !bytes.is_null() && (capacity == 0 || !out.is_null()) => s.read(key, usize::try_from(capacity).unwrap_or(usize::MAX)).map(|data| {
                    if !data.is_empty() {
                        std::ptr::copy_nonoverlapping(data.as_ptr(), out.cast(), data.len());
                    }
                    bytes.write(data.len() as u64);
                }),
                _ => Err(Status::Invalid),
            }
        };
        Status::from(result) as u32
    }
    unsafe extern "C" fn write_blob(user: *mut c_void, key: *const c_char, data: *const c_void, bytes: u64) -> u32 {
        // SAFETY: as read_blob; a size above the limit is refused before the data is looked at.
        let result = unsafe {
            match (user.cast::<Durable>().as_ref(), bounded(key, KEY_BYTES)) {
                (Some(s), Some(key)) if (bytes == 0 || !data.is_null()) && bytes <= s.limit => {
                    s.write(key, if bytes == 0 { &[] } else { slice::from_raw_parts(data.cast(), bytes as usize) })
                }
                _ => Err(Status::Invalid),
            }
        };
        Status::from(result) as u32
    }

    /// # Safety
    /// `d` is null or a valid description, `out` and `api` are null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_durable_create(d: *const Desc, out: *mut *mut Durable, api: *mut ArcadeStorage) -> Status {
        if out.is_null() || api.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(null_mut());
            api.write(ArcadeStorage { user: null_mut(), read: None, write: None });
            let Some(d) = d.as_ref().filter(|d| d.interface_version == VERSION && d.host.interface_version == VERSION) else { return Status::Invalid };
            let Some(profile) = bounded(d.profile, PROFILE_BYTES) else { return Status::Invalid };
            match Durable::new(Box::new(d.host), profile.to_bytes(), d.payload_schema, d.max_blob_bytes) {
                /* a host without its functions is told apart, but only when the rest of the name and schema is right */
                _ if d.payload_schema != 0 && names_a_profile(profile.to_bytes()) && (d.host.read_file.is_none() || d.host.replace_durable.is_none()) => Status::Unavailable,
                Err(e) => e,
                Ok(storage) => {
                    let storage = Box::new(storage);
                    api.write(interface(&storage));
                    out.write(Box::into_raw(storage));
                    Status::Ok
                }
            }
        }
    }
    fn names_a_profile(name: &[u8]) -> bool {
        plain_name(name, PROFILE_BYTES) && name != b"." && name != b".."
    }
    /// # Safety
    /// `s` is null or from `fgo_arcade_durable_create`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_durable_stats_get(s: *const Durable, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref().and_then(Durable::stats) {
                Some(stats) if !out.is_null() => {
                    out.write(stats);
                    Status::Ok
                }
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `s` is null or from `fgo_arcade_durable_create`, and not used afterwards when this returns OK.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_durable_destroy(s: *mut Durable) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if s.as_ref().is_none_or(|s| s.busy.get()) {
                return Status::Invalid;
            }
            drop(Box::from_raw(s));
        }
        Status::Ok
    }
}
