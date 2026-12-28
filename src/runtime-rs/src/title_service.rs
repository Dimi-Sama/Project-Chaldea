//! The title lists a caller supplies, in pages, and the one record beside them (contract: `src/runtime/title_service.h`).
//! Direct calls only: no transport, no account.
use crate::{
    Status,
    blob::{ArcadeStorage, Blobs, get32, get64},
};
use std::{cell::Cell, ffi::CStr};

const PAGE_ROWS: usize = 500;
const CACHE_BYTES: usize = 64;
const ROW_BYTES: u32 = 65536;
const CATALOG_BYTES: u64 = 16 * 1024 * 1024;
const TABLE_ROWS: u32 = 100_000;
const PROFILE_BYTES: u64 = 1024 * 1024;

/// `fgo_title_row`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Row {
    data: *const u8,
    bytes: u32,
    zero: u32,
}
/// `fgo_title_list`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct List {
    rows: *const Row,
    count: u32,
    zero: u32,
}
const NO_LIST: List = List { rows: std::ptr::null(), count: 0, zero: 0 };

/// `fgo_title_service`. The rows point into `_data`, which does not change while the service lives.
pub struct Titles {
    cache: [u8; CACHE_BYTES],
    tables: [Vec<Row>; 3],
    _data: Vec<Box<[u8]>>,
}
impl Titles {
    /// The page of a list from row `received`, and whether it is the last. None: there is no such list.
    fn page(&self, kind: i32, received: i64) -> Option<(usize, List, bool)> {
        let table = usize::try_from(kind).ok().filter(|&t| t < 3)?;
        let left = self.tables[table].get(usize::try_from(received).unwrap_or(0)..).unwrap_or_default();
        let page = &left[..left.len().min(PAGE_ROWS)];
        let list = if page.is_empty() { NO_LIST } else { List { rows: page.as_ptr(), count: page.len() as u32, zero: 0 } };
        Some((table, list, page.len() == left.len()))
    }
}

const PROFILE_KEY: &CStr = c"title.profile";
const PROFILE_MAGIC: &[u8; 8] = b"FGOPROF1";
const PROFILE_HEADER: usize = 24;

/// `fgo_title_profile_repository`.
pub struct Repository {
    storage: ArcadeStorage,
    schema: u32,
    limit: usize,
    /// The storage is working: it must not call back.
    busy: Cell<bool>,
}
impl Repository {
    fn with_storage<T>(&self, work: impl FnOnce(&ArcadeStorage) -> T) -> T {
        self.busy.set(true);
        let result = work(&self.storage);
        self.busy.set(false);
        result
    }
    fn save(&self, data: &[u8]) -> Result<(), Status> {
        let record = [PROFILE_MAGIC, &1u32.to_le_bytes()[..], &self.schema.to_le_bytes(), &(data.len() as u64).to_le_bytes(), data].concat();
        self.with_storage(|s| s.write(PROFILE_KEY, &record))
    }
    fn load(&self) -> Result<Vec<u8>, Status> {
        let mut record = self.with_storage(|s| s.read(PROFILE_KEY, PROFILE_HEADER + self.limit))?;
        let good = record.len() >= PROFILE_HEADER
            && record.starts_with(PROFILE_MAGIC)
            && get32(&record, 8) == 1
            && get32(&record, 12) == self.schema
            && get64(&record, 16) == (record.len() - PROFILE_HEADER) as u64;
        if good { Ok(record.split_off(PROFILE_HEADER)) } else { Err(Status::IoError) }
    }
}

mod ffi {
    use super::*;
    use crate::blob::{bounded, give};
    use std::{ffi::c_char, slice};

    /// `fgo_title_table`.
    #[repr(C)]
    pub struct Table {
        supplied: u32,
        count: u32,
        rows: *const Row,
    }
    /// `fgo_title_desc`.
    #[repr(C)]
    pub struct Desc {
        interface_version: u32,
        catalog_schema: u32,
        last_cache_load_time: *const c_char,
        tables: [Table; 3],
    }
    /// `fgo_title_setting_request`.
    #[repr(C)]
    pub struct Request {
        req_title_type: i32,
        zero: u32,
        received_size: i64,
    }
    /// `fgo_title_setting_response`.
    #[repr(C)]
    pub struct Response {
        cmd_result: u32,
        is_completed: u32,
        last_cache_load_time: *const c_char,
        lists: [List; 3],
    }
    /// `fgo_title_profile_desc`.
    #[repr(C)]
    pub struct RepositoryDesc {
        interface_version: u32,
        payload_schema: u32,
        max_payload_bytes: u64,
        storage: ArcadeStorage,
    }

    unsafe fn open(d: &Desc) -> Result<Titles, Status> {
        let (mut cache, mut total) = ([0; CACHE_BYTES], 0u64);
        // SAFETY: the promise of `fgo_title_service_open`.
        let text = unsafe { bounded(d.last_cache_load_time, CACHE_BYTES) }.unwrap_or_default().to_bytes();
        if d.interface_version != 1 || d.catalog_schema != 1 || text.is_empty() || !text.iter().all(|c| (32..=126).contains(c)) {
            return Err(Status::Invalid);
        }
        cache[..text.len()].copy_from_slice(text);
        let mut add = |bytes: u64| {
            total += bytes;
            if total > CATALOG_BYTES { Err(Status::Invalid) } else { Ok(()) }
        };
        let mut given: [&[Row]; 3] = [&[]; 3];
        for (to, table) in given.iter_mut().zip(&d.tables) {
            if table.supplied == 0 {
                return Err(Status::Unavailable);
            }
            if table.supplied != 1 || table.count > TABLE_ROWS || (table.count != 0 && table.rows.is_null()) {
                return Err(Status::Invalid);
            }
            add(u64::from(table.count) * size_of::<Row>() as u64)?;
            if table.count != 0 {
                // SAFETY: the same promise.
                *to = unsafe { slice::from_raw_parts(table.rows, table.count as usize) };
            }
            for row in *to {
                if row.data.is_null() || !(1..=ROW_BYTES).contains(&row.bytes) {
                    return Err(Status::Invalid);
                }
                add(row.bytes.into())?;
            }
        }
        /* everything is copied only once it is all accepted */
        let mut data = Vec::new();
        let tables = given.map(|rows| {
            let copy = |row: &Row| {
                // SAFETY: the same promise.
                let bytes: Box<[u8]> = unsafe { slice::from_raw_parts(row.data, row.bytes as usize) }.into();
                let copied = Row { data: bytes.as_ptr(), bytes: row.bytes, zero: 0 };
                data.push(bytes);
                copied
            };
            rows.iter().map(copy).collect()
        });
        Ok(Titles { cache, tables, _data: data })
    }
    /// # Safety
    /// Every function here: pointers are null or valid for the size beside them, texts end with a NUL.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_service_open(desc: *const Desc, out: *mut *mut Titles) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            let Some(desc) = desc.as_ref() else { return Status::Invalid };
            open(desc).map(|t| out.write(Box::into_raw(Box::new(t)))).into()
        }
    }
    /// # Safety
    /// `t` is null or from `fgo_title_service_open`; neither it nor a view of it is used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_service_close(t: *mut Titles) {
        if !t.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(t) });
        }
    }
    /// # Safety
    /// See `fgo_title_service_open`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_get_title_setting(t: *const Titles, request: *const Request, out: *mut Response) -> Status {
        const LISTED: u32 = 1;
        const NO_SUCH_LIST: u32 = 2;
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let mut answer = Response { cmd_result: 0, is_completed: 0, last_cache_load_time: std::ptr::null(), lists: [NO_LIST; 3] };
            let (Some(t), Some(r)) = (t.as_ref(), request.as_ref()) else {
                out.write(answer);
                return Status::Invalid;
            };
            answer.last_cache_load_time = t.cache.as_ptr().cast();
            (answer.cmd_result, answer.is_completed) = (NO_SUCH_LIST, 1);
            if let Some((table, list, last)) = t.page(r.req_title_type, r.received_size) {
                (answer.cmd_result, answer.is_completed, answer.lists[table]) = (LISTED, last.into(), list);
            }
            out.write(answer);
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_title_service_open`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_dispatch(t: *const Titles, command: *const c_char, request: *const Request, out: *mut Response) -> Status {
        if t.is_null() || command.is_null() || request.is_null() || out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            if CStr::from_ptr(command) != c"get_title_setting" {
                return Status::Unavailable;
            }
            fgo_title_get_title_setting(t, request, out)
        }
    }

    /// # Safety
    /// See `fgo_title_service_open`; the storage outlives the repository.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_profile_open(desc: *const RepositoryDesc, out: *mut *mut Repository) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            let Some(d) = desc.as_ref() else { return Status::Invalid };
            if d.interface_version != 1 || d.payload_schema == 0 || d.max_payload_bytes > PROFILE_BYTES {
                return Status::Invalid;
            }
            if d.storage.read.is_none() || d.storage.write.is_none() {
                return Status::Unavailable;
            }
            let limit = if d.max_payload_bytes == 0 { PROFILE_BYTES } else { d.max_payload_bytes } as usize;
            out.write(Box::into_raw(Box::new(Repository { storage: d.storage, schema: d.payload_schema, limit, busy: Cell::new(false) })));
        }
        Status::Ok
    }
    unsafe fn idle<'a>(r: *const Repository) -> Option<&'a Repository> {
        // SAFETY: null or an open repository, from the functions below.
        unsafe { r.as_ref() }.filter(|r| !r.busy.get())
    }
    /// # Safety
    /// See `fgo_title_service_open`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_profile_save(r: *mut Repository, data: *const u8, bytes: u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match idle(r) {
                Some(r) if bytes == 0 => r.save(&[]).into(),
                Some(r) if !data.is_null() && bytes <= r.limit as u64 => r.save(slice::from_raw_parts(data, bytes as usize)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// See `fgo_title_service_open`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_profile_load(r: *mut Repository, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        if bytes.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            bytes.write(0);
            match idle(r) {
                Some(r) if capacity == 0 || !out.is_null() => r.load().and_then(|data| give(&data, out, capacity, bytes)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `r` is null or from `fgo_title_profile_open`, and not used afterwards if this is OK.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_profile_close(r: *mut Repository) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if idle(r).is_none() {
                return Status::Invalid;
            }
            drop(Box::from_raw(r));
        }
        Status::Ok
    }
}
