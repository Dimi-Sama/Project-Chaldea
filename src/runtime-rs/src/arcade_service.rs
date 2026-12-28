//! The cabinet service the game talks to, answered inside this process (contract: `src/runtime/arcade_service.h`).
//!
//! Authentication, accounting, payment and machine identity are never answered: a request to one of them stays unserved.
use crate::{
    Status,
    blob::{ArcadeStorage, Blobs, get16, get32},
    network_state::{self, Network},
};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    sync::{Mutex, PoisonError},
};

const VERSION: u32 = 1;
const INFO_BYTES: usize = 1024;
const RECORDS: usize = 64;
const RECORD_BYTES: u32 = 1 << 20;
const START_PARAMETER_BYTES: u64 = 65536;
const LAN_COUNT_PENDING: i32 = -1;
const LAN_SEARCH_NS: u64 = 420 * 1_000_000_000;

/// What a subsystem of the game's service library is.
#[derive(Clone, Copy, PartialEq)]
pub(crate) enum Class {
    LocalDevice = 1,
    LocalSession = 3,
    NetworkService = 4,
    Protected = 5,
}
pub(crate) const PROCESS: u32 = 0;
pub(crate) const ERROR: u32 = 1;
pub(crate) const BACKUP: u32 = 2;
pub(crate) const CREDIT: u32 = 7;
pub(crate) const SEQUENCE: u32 = 8;
pub(crate) const SUBSYSTEMS: [(&CStr, Class); 17] = [
    (c"process", Class::LocalSession),
    (c"error", Class::LocalSession),
    (c"backup", Class::LocalSession),
    (c"board_io", Class::LocalDevice),
    (c"network", Class::NetworkService),
    (c"usb_device", Class::LocalDevice),
    (c"usb_io", Class::LocalDevice),
    (c"credit", Class::LocalSession),
    (c"sequence", Class::LocalSession),
    (c"aime", Class::Protected),
    (c"allnet_accounting", Class::Protected),
    (c"abaas_log", Class::NetworkService),
    (c"emoney", Class::Protected),
    (c"aime_pay", Class::Protected),
    (c"jvs", Class::LocalDevice),
    (c"can", Class::LocalDevice),
    (c"apm", Class::NetworkService),
];

/// `fgo_credit_configuration`: the operator's ordinary credit settings; version 0 is "not configured".
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Credit {
    pub(crate) version: u32,
    pub(crate) coin_to_credit: u32,
    pub(crate) free_play: u32,
    pub(crate) game_cost: u32,
}
impl Credit {
    pub(crate) fn valid(&self) -> bool {
        match self.version {
            0 => self.coin_to_credit == 0 && self.free_play == 0 && self.game_cost == 0,
            1 => self.free_play <= 1 && self.game_cost <= 9 && matches!(self.coin_to_credit, 1 | 2),
            _ => false,
        }
    }
}

/// `fgo_arcade_lan_install`.
#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct LanInstall {
    pub(crate) configured: u32,
    pub(crate) role: LanRole,
    pub(crate) exit_needed: u32,
    pub(crate) server_count: i32,
}
#[repr(transparent)]
#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) struct LanRole(u32);
impl LanRole {
    const NONE: Self = Self(0);
    pub(crate) const CLIENT: Self = Self(1);
    pub(crate) const SERVER: Self = Self(2);
}

/// `fgo_arcade_machine`.
#[repr(C)]
#[derive(Clone)]
pub struct Machine {
    pub(crate) ready: u32,
    pub(crate) zero: u32,
    pub(crate) boot_clock: u64,
    pub(crate) player_count: u32,
    pub(crate) language: [u8; 16],
    pub(crate) game_id: [u8; 8],
    pub(crate) display_count: u32,
    pub(crate) display: [[u32; 2]; 2],
    /// Protected: always 0 here, as is the next one.
    pub(crate) machine_identity_available: u32,
    pub(crate) network_authentication_available: u32,
    pub(crate) backup_alive: u32,
    pub(crate) network: Network,
    pub(crate) lan_install: LanInstall,
    pub(crate) credit_configuration: Credit,
    pub(crate) play_session: u32,
    pub(crate) playing: [u8; 4],
    pub(crate) credit_unit: u32,
}

/// `fgo_arcade_service_stats`.
#[repr(C)]
#[derive(Clone, Default)]
pub struct Stats {
    requests_served: u64,
    requests_unserved: u64,
    requests_protected_refused: u64,
    game_process_registered: u32,
    game_process_id: u32,
    game_exit_announced: u32,
    game_exit_next: u32,
    storage_reads: u64,
    storage_writes: u64,
    backup_records: u32,
    backup_records_restored: u32,
    errors_recorded: u64,
    last_error_number: u32,
    last_error_sub_number: u32,
    start_parameters_accepted: u32,
    start_parameters_rejected: u32,
    play_begins: u64,
    play_ends: u64,
    play_refused: u64,
    free_play_admissions: u64,
    free_play_refused: u64,
}

/// Records kept in memory, for a host that supplies no storage.
#[derive(Default)]
struct Memory(Vec<(CString, Vec<u8>)>);
impl Memory {
    const SLOTS: usize = 32;
    fn write(&mut self, key: &CStr, data: &[u8]) -> Result<(), Status> {
        if let Some(slot) = self.0.iter_mut().find(|s| *s.0 == *key) {
            slot.1 = data.to_vec();
        } else if self.0.len() < Self::SLOTS {
            self.0.push((key.to_owned(), data.to_vec()));
        } else {
            return Err(Status::Unavailable);
        }
        Ok(())
    }
}
enum Storage {
    Host(ArcadeStorage),
    Memory(Memory),
}

/// The records the game declared: its short name for them and their sizes.
#[derive(Default)]
struct Declared {
    owner: String,
    sizes: Vec<u32>,
}
impl Declared {
    /// Owner as 5 UTF-16LE units, 2 bytes of padding, u32 count, then {u32 device, u32 size} for each record.
    fn read(info: &[u8]) -> Option<Self> {
        let (head, records) = info.split_at_checked(16)?;
        let mut owner = String::new();
        for unit in head[..8].as_chunks::<2>().0 {
            match unit {
                [0, _] => break,
                [_, high] if *high != 0 => break,
                [c, _] if c.is_ascii_uppercase() || c.is_ascii_digit() => owner.push(c.to_ascii_lowercase().into()),
                _ => return None,
            }
        }
        let count = get32(head, 12) as usize;
        if owner.is_empty() || !(1..=RECORDS).contains(&count) {
            return None;
        }
        let sizes: Vec<u32> = records.get(..8 * count)?.as_chunks::<8>().0.iter().map(|r| get32(r, 4)).collect();
        sizes.iter().all(|s| (1..=RECORD_BYTES).contains(s)).then_some(Self { owner, sizes })
    }
    /// The storage key of a record of that size.
    fn key(&self, index: u32, bytes: usize) -> Result<CString, Status> {
        let size = self.sizes.get(index as usize).ok_or(Status::Invalid)?;
        if *size as usize != bytes {
            return Err(Status::Invalid);
        }
        CString::new(format!("backup.{}.{index:02}", self.owner)).map_err(|_| Status::Invalid)
    }
}

/// The start parameters the game wrote for its service: a strict reader that only looks for `lan_install`.
mod start {
    struct Text<'a>(&'a [u8]);
    type Read<T> = Option<T>;
    #[derive(Default)]
    pub struct Lan {
        named: bool,
        pub enable: Option<bool>,
        pub server: Option<bool>,
    }
    impl<'a> Text<'a> {
        fn space(&mut self) {
            let n = self.0.iter().take_while(|c| matches!(c, b' ' | b'\t' | b'\r' | b'\n')).count();
            self.0 = &self.0[n..];
        }
        /// The next byte after spaces, left in place.
        fn next(&mut self) -> Read<u8> {
            self.space();
            self.0.first().copied()
        }
        fn take(&mut self, wanted: u8) -> Read<()> {
            (self.next()? == wanted).then(|| self.0 = &self.0[1..])
        }
        /// The raw text between two quotes.
        fn string(&mut self) -> Read<&'a [u8]> {
            self.take(b'"')?;
            let mut n = 0;
            loop {
                match *self.0.get(n)? {
                    b'"' => break,
                    0..0x20 => return None,
                    b'\\' => n += 2,
                    _ => n += 1,
                }
            }
            let text = &self.0[..n];
            self.0 = &self.0[n + 1..];
            Some(text)
        }
        /// Skips any value.
        fn value(&mut self) -> Read<()> {
            let mut depth = 0u32;
            loop {
                match self.next()? {
                    b'"' => drop(self.string()?),
                    c @ (b'{' | b'[' | b'}' | b']' | b',' | b':') => {
                        match c {
                            b'{' | b'[' if depth < 32 => depth += 1,
                            b'}' | b']' if depth > 0 => depth -= 1,
                            b',' | b':' if depth > 0 => {}
                            _ => return None,
                        }
                        self.0 = &self.0[1..];
                    }
                    _ => {
                        let n = self.0.iter().take_while(|c| !b" \t\r\n,:{}[]\"\0".contains(c)).count();
                        self.0 = &self.0[n..];
                        if n == 0 {
                            return None;
                        }
                    }
                }
                if depth == 0 {
                    return Some(());
                }
            }
        }
        fn boolean(&mut self) -> Read<bool> {
            self.space();
            let value = self.0.starts_with(b"true");
            self.0 = self.0.strip_prefix(b"true").or_else(|| self.0.strip_prefix(b"false"))?;
            self.0.first().is_none_or(|c| b" \t\r\n,}".contains(c)).then_some(value)
        }
        fn object(&mut self, mut member: impl FnMut(&mut Self, &[u8]) -> Read<()>) -> Read<()> {
            self.take(b'{')?;
            if self.next() == Some(b'}') {
                return self.take(b'}');
            }
            loop {
                self.space();
                let key = self.string()?;
                self.take(b':')?;
                member(self, key)?;
                if self.next()? == b'}' {
                    return self.take(b'}');
                }
                self.take(b',')?;
            }
        }
    }
    /// None: malformed, a key given twice, or a section that does not say whether it is enabled.
    pub fn read(json: &[u8]) -> Option<Lan> {
        let (mut text, mut lan) = (Text(json), Lan::default());
        text.object(|t, key| {
            if key != b"lan_install" {
                return t.value();
            }
            if std::mem::replace(&mut lan.named, true) {
                return None;
            }
            t.object(|t, key| {
                let to = match key {
                    b"enable" => &mut lan.enable,
                    b"server" => &mut lan.server,
                    _ => return t.value(),
                };
                if to.is_some() {
                    return None;
                }
                *to = Some(t.boolean()?);
                Some(())
            })
        })?;
        text.space();
        (text.0.is_empty() && (!lan.named || lan.enable.is_some())).then_some(lan)
    }
}

struct Clock {
    now: unsafe extern "C" fn(*mut c_void) -> u64,
    user: *mut c_void,
}

/// The local backend.
struct Local {
    machine: Machine,
    storage: Storage,
    declared: Declared,
    stats: Stats,
    clock: Option<Clock>,
    lan_search_started: u64,
}
impl Local {
    fn now(&self) -> Option<u64> {
        // SAFETY: the clock the host gave for the life of the service.
        self.clock.as_ref().map(|c| unsafe { (c.now)(c.user) })
    }
    /// A server counts itself. A client has nobody to find here: it waits as long as the reference service, then reports none.
    fn machine(&self) -> Machine {
        let searched = || self.now().and_then(|now| now.checked_sub(self.lan_search_started)).is_some_and(|t| t > LAN_SEARCH_NS);
        let mut m = self.machine.clone();
        m.lan_install.server_count = match m.lan_install.role {
            LanRole::SERVER => 1,
            LanRole::CLIENT if searched() => 0,
            _ => LAN_COUNT_PENDING,
        };
        m
    }
    fn start_parameters(&mut self, json: &[u8]) -> Result<(), Status> {
        let Some(lan) = start::read(json) else {
            self.stats.start_parameters_rejected += 1;
            return Err(Status::Invalid);
        };
        let role = match (lan.enable, lan.server) {
            (Some(true), Some(true)) => LanRole::SERVER,
            (Some(true), _) => LanRole::CLIENT,
            _ => LanRole::NONE,
        };
        self.machine.lan_install = LanInstall { configured: 1, role, exit_needed: 0, server_count: LAN_COUNT_PENDING };
        self.lan_search_started = self.now().unwrap_or(0);
        self.stats.start_parameters_accepted += 1;
        Ok(())
    }

    /// Whether the request succeeded; Unavailable leaves it unanswered.
    fn request(&mut self, subsystem: u32, task: u32, info: &[u8]) -> Result<bool, Status> {
        if SUBSYSTEMS[subsystem as usize].1 == Class::Protected {
            /* no authentication, accounting, payment or identity result is ever produced here */
            self.stats.requests_protected_refused += 1;
            return Err(Status::Unavailable);
        }
        let answer = match (subsystem, task) {
            (ERROR, 1) => self.error(info)?,
            /* the game names its process, or announces its end: only noted */
            (PROCESS, 3) if info.len() >= 4 => {
                (self.stats.game_process_id, self.stats.game_process_registered) = (get32(info, 0), 1);
                true
            }
            (PROCESS, 0) if info.len() >= 4 => {
                (self.stats.game_exit_next, self.stats.game_exit_announced) = (get32(info, 0), 1);
                true
            }
            (SEQUENCE, 1 | 3) if self.machine.play_session != 0 && info.len() >= 4 => self.play(get32(info, 0), task == 1),
            (CREDIT, 2) if self.machine.credit_unit != 0 && info.len() >= 8 => self.free_play(info),
            (BACKUP, 0) => match Declared::read(info) {
                Some(declared) => {
                    self.stats.backup_records = declared.sizes.len() as u32;
                    self.machine.backup_alive = 1;
                    self.declared = declared;
                    true
                }
                None => false,
            },
            /* the records it names came through `record_write` before and are on disk */
            (BACKUP, 1) => !self.declared.sizes.is_empty(),
            _ => {
                self.stats.requests_unserved += 1;
                return Err(Status::Unavailable);
            }
        };
        self.stats.requests_served += 1;
        Ok(answer)
    }
    /// A diagnostic of the game: noted, never cleared.
    fn error(&mut self, info: &[u8]) -> Result<bool, Status> {
        if info.len() != 4 {
            return Err(Status::Invalid);
        }
        let (number, sub_number) = (get16(info, 0), get16(info, 2));
        if number == 0 || sub_number > 999 {
            return Err(Status::Invalid);
        }
        (self.stats.last_error_number, self.stats.last_error_sub_number) = (number.into(), sub_number.into());
        self.stats.errors_recorded += 1;
        Ok(true)
    }
    /// A player's session begins or ends. No accounting, card or cost is involved.
    fn play(&mut self, player: u32, begin: bool) -> bool {
        let playing = self.machine.playing.iter_mut().take(self.machine.player_count as usize).nth(player as usize);
        match playing.filter(|p| (**p == 0) == begin) {
            Some(p) => {
                *p = begin.into();
                *(if begin { &mut self.stats.play_begins } else { &mut self.stats.play_ends }) += 1;
                true
            }
            None => {
                self.stats.play_refused += 1;
                false
            }
        }
    }
    /// "Pay the game cost" with the operator's free play on: the game's own library asks for no credit then, so nothing is
    /// owed, taken or counted. {u32 player, u16 cost index, u16 count}, with the library's own limits.
    fn free_play(&mut self, info: &[u8]) -> bool {
        let good = self.machine.credit_configuration.free_play == 1
            && get32(info, 0) < self.machine.player_count
            && get16(info, 4) < 8
            && (1..=99).contains(&get16(info, 6));
        *(if good { &mut self.stats.free_play_admissions } else { &mut self.stats.free_play_refused }) += 1;
        good
    }

    fn record_read(&mut self, index: u32, out: &mut [u8]) -> Result<(), Status> {
        let key = self.declared.key(index, out.len())?;
        self.stats.storage_reads += 1;
        let data = match &self.storage {
            Storage::Host(s) => s.read(&key, out.len())?,
            Storage::Memory(m) => m.0.iter().find(|s| s.0 == key).ok_or(Status::Unavailable)?.1.clone(),
        };
        if data.len() > out.len() {
            return Err(Status::Invalid);
        }
        if data.len() < out.len() {
            return Err(Status::Unavailable); /* a record of another layout is absent, never applied in part */
        }
        out.copy_from_slice(&data);
        self.stats.backup_records_restored += 1;
        Ok(())
    }
    fn record_write(&mut self, index: u32, data: &[u8]) -> Result<(), Status> {
        let key = self.declared.key(index, data.len())?;
        self.stats.storage_writes += 1;
        match &mut self.storage {
            Storage::Host(s) => s.write(&key, data),
            Storage::Memory(m) => m.write(&key, data),
        }
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::{ptr, slice};

    /// `fgo_arcade_request`.
    #[repr(C)]
    pub struct Request {
        pub(crate) subsystem: u32,
        pub(crate) task: u32,
        pub(crate) info: *const u8,
        pub(crate) info_bytes: u32,
    }
    /// `fgo_arcade_reply`.
    #[repr(C)]
    pub struct Reply {
        pub(crate) succeeded: u32,
    }
    type Sizes = [u32; RECORDS];
    /// `fgo_arcade_service_api`. Statuses come back as numbers and are passed on as they are.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Api {
        interface_version: u32,
        user: *mut c_void,
        machine: Option<unsafe extern "C" fn(*mut c_void, *mut Machine) -> u32>,
        request: Option<unsafe extern "C" fn(*mut c_void, *const Request, *mut Reply) -> u32>,
        stats: Option<unsafe extern "C" fn(*mut c_void, *mut Stats) -> u32>,
        backup_layout: Option<unsafe extern "C" fn(*mut c_void, *mut u32, *mut Sizes) -> u32>,
        backup_read: Option<unsafe extern "C" fn(*mut c_void, u32, *mut u8, u32) -> u32>,
        backup_write: Option<unsafe extern "C" fn(*mut c_void, u32, *const u8, u32) -> u32>,
        destroy: Option<unsafe extern "C" fn(*mut c_void) -> u32>,
        start_parameters: Option<unsafe extern "C" fn(*mut c_void, *const u8, u64) -> u32>,
    }
    /// `fgo_arcade_service`: a table bound to its state.
    pub struct Service {
        api: Api,
    }
    const OK: u32 = Status::Ok as u32;
    const INVALID: u32 = Status::Invalid as u32;
    const UNAVAILABLE: u32 = Status::Unavailable as u32;

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_arcade_subsystem_class(subsystem: u32) -> u32 {
        SUBSYSTEMS.get(subsystem as usize).map_or(0, |s| s.1 as u32)
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_arcade_subsystem_name(subsystem: u32) -> *const c_char {
        SUBSYSTEMS.get(subsystem as usize).map_or(ptr::null(), |s| s.0.as_ptr())
    }
    /// # Safety
    /// Every function here: pointers are null or valid for the size beside them, texts end with a NUL, and a service is null
    /// or from one of the two create functions and not yet destroyed.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_credit_configuration_validate(c: *const Credit) -> Status {
        // SAFETY: the caller's promise.
        if unsafe { c.as_ref() }.is_some_and(Credit::valid) { Status::Ok } else { Status::Invalid }
    }

    /// # Safety
    /// See `fgo_credit_configuration_validate`; the functions of the table work with its `user` until it is destroyed.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_create(api: *const Api, out: *mut *mut Service) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(api), false) = (api.as_ref(), out.is_null()) else { return INVALID };
            let whole = api.machine.is_some()
                && api.request.is_some()
                && api.stats.is_some()
                && api.backup_layout.is_some()
                && api.backup_read.is_some()
                && api.backup_write.is_some();
            if api.interface_version != VERSION || !whole {
                return INVALID;
            }
            out.write(Box::into_raw(Box::new(Service { api: *api })));
        }
        OK
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`; the service is gone if this is OK.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_destroy(service: *mut Service) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(api) = service.as_ref().map(|s| s.api) else { return INVALID };
            let status = api.destroy.map_or(OK, |destroy| destroy(api.user));
            if status == OK {
                drop(Box::from_raw(service));
            }
            status
        }
    }
    /// Calls a function of the table; a missing one is unavailable.
    macro_rules! forward {
        ($service:ident, $good:expr, $function:ident($($argument:expr),*)) => {{
            // SAFETY: the promise of the exported function, and of the table's owner.
            unsafe {
                match $service.as_ref() {
                    Some(s) if $good => s.api.$function.map_or(UNAVAILABLE, |f| f(s.api.user, $($argument),*)),
                    _ => INVALID,
                }
            }
        }};
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_machine(service: *mut Service, out: *mut Machine) -> u32 {
        forward!(service, !out.is_null(), machine(out))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_request(service: *mut Service, request: *const Request, reply: *mut Reply) -> u32 {
        let good = |r: &Request| (r.subsystem as usize) < SUBSYSTEMS.len() && r.info_bytes as usize <= INFO_BYTES && (r.info_bytes == 0 || !r.info.is_null());
        forward!(service, !reply.is_null() && request.as_ref().is_some_and(good), request(request, reply))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_stats_get(service: *mut Service, out: *mut Stats) -> u32 {
        forward!(service, !out.is_null(), stats(out))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_start_parameters(service: *mut Service, json: *const u8, bytes: u64) -> u32 {
        forward!(service, !json.is_null() && (1..=START_PARAMETER_BYTES).contains(&bytes), start_parameters(json, bytes))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_backup_layout(service: *mut Service, count: *mut u32, sizes: *mut Sizes) -> u32 {
        forward!(service, !count.is_null() && !sizes.is_null(), backup_layout(count, sizes))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_backup_read(service: *mut Service, index: u32, out: *mut u8, bytes: u32) -> u32 {
        forward!(service, !out.is_null() && bytes != 0 && (index as usize) < RECORDS, backup_read(index, out, bytes))
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_service_backup_write(service: *mut Service, index: u32, data: *const u8, bytes: u32) -> u32 {
        forward!(service, !data.is_null() && bytes != 0 && (index as usize) < RECORDS, backup_write(index, data, bytes))
    }

    /* ---- the local backend behind that table; its arguments were checked above ---- */

    unsafe fn local<T>(user: *mut c_void, work: impl FnOnce(&mut Local) -> T) -> T {
        // SAFETY: `user` is the `Mutex<Local>` made by `fgo_arcade_local_create`.
        let state = unsafe { &*user.cast::<Mutex<Local>>() };
        work(&mut state.lock().unwrap_or_else(PoisonError::into_inner))
    }
    fn number(result: Result<(), Status>) -> u32 {
        Status::from(result) as u32
    }
    unsafe extern "C" fn local_machine(user: *mut c_void, out: *mut Machine) -> u32 {
        // SAFETY: checked arguments, as in every function below.
        unsafe { out.write(local(user, |l| l.machine())) };
        OK
    }
    unsafe extern "C" fn local_request(user: *mut c_void, request: *const Request, reply: *mut Reply) -> u32 {
        unsafe {
            let r = &*request;
            let info = if r.info_bytes == 0 { &[] } else { slice::from_raw_parts(r.info, r.info_bytes as usize) };
            number(local(user, |l| l.request(r.subsystem, r.task, info)).map(|succeeded| (*reply).succeeded = succeeded.into()))
        }
    }
    unsafe extern "C" fn local_stats(user: *mut c_void, out: *mut Stats) -> u32 {
        unsafe { out.write(local(user, |l| l.stats.clone())) };
        OK
    }
    unsafe extern "C" fn local_layout(user: *mut c_void, count: *mut u32, sizes: *mut Sizes) -> u32 {
        unsafe {
            local(user, |l| {
                let mut all = [0; RECORDS];
                let declared = &l.declared.sizes;
                all[..declared.len()].copy_from_slice(declared);
                sizes.write(all);
                count.write(declared.len() as u32);
                if declared.is_empty() { UNAVAILABLE } else { OK }
            })
        }
    }
    unsafe extern "C" fn local_record_read(user: *mut c_void, index: u32, out: *mut u8, bytes: u32) -> u32 {
        unsafe { number(local(user, |l| l.record_read(index, slice::from_raw_parts_mut(out, bytes as usize)))) }
    }
    unsafe extern "C" fn local_record_write(user: *mut c_void, index: u32, data: *const u8, bytes: u32) -> u32 {
        unsafe { number(local(user, |l| l.record_write(index, slice::from_raw_parts(data, bytes as usize)))) }
    }
    unsafe extern "C" fn local_start_parameters(user: *mut c_void, json: *const u8, bytes: u64) -> u32 {
        unsafe { number(local(user, |l| l.start_parameters(slice::from_raw_parts(json, bytes as usize)))) }
    }
    unsafe extern "C" fn local_destroy(user: *mut c_void) -> u32 {
        drop(unsafe { Box::from_raw(user.cast::<Mutex<Local>>()) });
        OK
    }

    /// `fgo_arcade_local_desc`.
    #[repr(C)]
    pub struct LocalDesc {
        pub(crate) interface_version: u32,
        pub(crate) boot_clock: u64,
        pub(crate) player_count: u32,
        pub(crate) language: *const c_char,
        pub(crate) game_id: *const c_char,
        pub(crate) display_width: u32,
        pub(crate) display_height: u32,
        pub(crate) storage: ArcadeStorage,
        pub(crate) monotonic_ns: Option<unsafe extern "C" fn(*mut c_void) -> u64>,
        pub(crate) clock_user: *mut c_void,
        pub(crate) network: network_state::Desc,
        pub(crate) credit_configuration: Credit,
        pub(crate) local_play_session: u32,
        pub(crate) local_free_play: u32,
    }
    /// A printable text that fits with its NUL; null is "".
    unsafe fn text<const N: usize>(p: *const c_char) -> Result<[u8; N], Status> {
        // SAFETY: null or a C string, from the function below.
        let text = if p.is_null() { &[] } else { unsafe { CStr::from_ptr(p) }.to_bytes() };
        let mut out = [0; N];
        if text.len() >= N || !text.iter().all(|c| (0x20..=0x7e).contains(c)) {
            return Err(Status::Invalid);
        }
        out[..text.len()].copy_from_slice(text);
        Ok(out)
    }
    unsafe fn create(d: &LocalDesc) -> Result<Local, Status> {
        let storage = match (d.storage.read, d.storage.write) {
            (Some(_), Some(_)) => Storage::Host(d.storage),
            (None, None) => Storage::Memory(Memory::default()),
            _ => return Err(Status::Invalid),
        };
        let free_play = d.local_free_play == 0 || (d.local_free_play == 1 && d.credit_configuration.free_play == 1);
        if d.interface_version != VERSION
            || d.boot_clock == 0
            || !(1..=4).contains(&d.player_count)
            || d.display_width == 0
            || d.display_height == 0
            || !d.credit_configuration.valid()
            || !free_play
        {
            return Err(Status::Invalid);
        }
        let offline = network_state::Desc::OFFLINE;
        // SAFETY: the promise of the function below.
        let (language, game_id, network) =
            unsafe { (text(d.language)?, text(d.game_id)?, network_state::configure(if d.network.version == 0 { &offline } else { &d.network })?) };
        let machine = Machine {
            ready: 1,
            zero: 0,
            boot_clock: d.boot_clock,
            player_count: d.player_count,
            language,
            game_id,
            display_count: 1,
            display: [[d.display_width, d.display_height], [0; 2]],
            machine_identity_available: 0,
            network_authentication_available: 0,
            backup_alive: 0,
            network,
            lan_install: LanInstall { configured: 0, role: LanRole::NONE, exit_needed: 0, server_count: LAN_COUNT_PENDING },
            credit_configuration: d.credit_configuration,
            play_session: (d.local_play_session == 1).into(),
            playing: [0; 4],
            credit_unit: d.local_free_play,
        };
        let clock = d.monotonic_ns.map(|now| Clock { now, user: d.clock_user });
        Ok(Local { machine, storage, declared: Declared::default(), stats: Stats::default(), clock, lan_search_started: 0 })
    }
    /// # Safety
    /// See `fgo_credit_configuration_validate`; the storage and the clock outlive the service.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_local_create(desc: *const LocalDesc, out: *mut *mut Service) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(desc), false) = (desc.as_ref(), out.is_null()) else { return INVALID };
            let local = match create(desc) {
                Ok(local) => local,
                Err(status) => return status as u32,
            };
            let api = Api {
                interface_version: VERSION,
                user: Box::into_raw(Box::new(Mutex::new(local))).cast(),
                machine: Some(local_machine),
                request: Some(local_request),
                stats: Some(local_stats),
                backup_layout: Some(local_layout),
                backup_read: Some(local_record_read),
                backup_write: Some(local_record_write),
                destroy: Some(local_destroy),
                start_parameters: Some(local_start_parameters),
            };
            fgo_arcade_service_create(&api, out)
        }
    }
}
