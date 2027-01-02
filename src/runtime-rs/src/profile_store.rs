//! Master slots of an installation: one directory each, with its save, its backups and its lock
//! (contract: `src/runtime/profile_store.h`). Records are only copied whole and read back; nothing here makes or repairs one.
use crate::{
    Status,
    arcade_storage::{Durable, Host},
    blob::{Blobs, Result},
    card_box, host, local_chapter,
    local_growth,
    local_issue::{self, Ledger},
    local_master::{self, Master, NAME_BYTES, REGISTERED},
    local_play, local_present, local_profile, local_quest, local_sortie,
};
use std::{
    ffi::{CStr, CString},
    fs::{self, File, OpenOptions},
    io::Write,
    path::PathBuf,
};

pub const ID_BYTES: usize = 32;
pub const PATH_BYTES: usize = 4096;
const LABEL_BYTES: usize = 96;
pub const BACKUP_BYTES: usize = 48;
const NAME_MAX: usize = 256;
const BLOB_MAX: usize = local_growth::BLOB_MAX;
/// Names inside the records of a slot (and its backups), and of a developer session.
const SLOT_STORE: &str = "master";
const SESSION_STORE: &str = "cabinet";
const KEYS: [&CStr; 10] = [
    local_master::KEY,
    local_profile::KEY,
    local_issue::KEY,
    local_sortie::KEY,
    local_quest::KEY,
    local_play::KEY,
    local_growth::KEY,
    card_box::KEY,
    local_present::KEY,
    local_chapter::KEY,
];
const FNV_OFFSET: u64 = 0xcbf2_9ce4_8422_2325;
const FNV_PRIME: u64 = 0x0000_0100_0000_01b3;

/// An absolute path as `host` gives and takes it.
#[derive(Clone)]
struct Place(Vec<u8>);
impl Place {
    /// The canonical form of a root.
    fn root(path: &CStr) -> Result<Self> {
        host::root(path.to_bytes()).map(Self)
    }
    fn join(&self, name: impl AsRef<[u8]>) -> Result<Self> {
        let path = [&self.0, b"/".as_slice(), name.as_ref()].concat();
        if path.len() < host::PATH_BYTES && !path.contains(&0) { Ok(Self(path)) } else { Err(Status::Invalid) }
    }
    fn os(&self) -> Result<PathBuf> {
        host::os(&self.0)
    }
    fn is_directory(&self) -> bool {
        host::directory(&self.0, false).is_ok()
    }
    fn make_directory(&self) -> Result<()> {
        host::directory(&self.0, true)
    }
    /// Notes a failed system call for the diagnostics and returns its status.
    fn failure(&self, operation: &str, status: Status, error: &std::io::Error) -> Status {
        host::failure(operation, &self.0, status, error.raw_os_error().unwrap_or(0))
    }
    /// Names and whether each is a directory. Links are left out; a directory that does not exist is empty.
    fn entries(&self) -> Result<Vec<(String, bool)>> {
        let list = match fs::read_dir(self.os()?) {
            Ok(list) => list,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
            Err(e) => return Err(self.failure("opendir-profiles", Status::IoError, &e)),
        };
        let entry = |e: fs::DirEntry| {
            let (name, about) = (e.file_name().into_string().ok()?, e.metadata().ok()?);
            (name.len() < NAME_MAX && !is_link(&about)).then_some((name, about.is_dir()))
        };
        Ok(list.map_while(|e| e.ok()).filter_map(entry).collect())
    }
    /// Only for a directory made in the same operation (a slot or a backup that failed).
    fn remove_tree(&self) {
        if !self.is_directory() {
            return;
        }
        for (name, directory) in self.entries().unwrap_or_default() {
            match self.join(name) {
                Ok(path) if directory => path.remove_tree(),
                Ok(path) => drop(path.os().map(fs::remove_file)),
                Err(_) => {}
            }
        }
        let _ = self.os().map(fs::remove_dir);
    }
}
#[cfg(windows)]
fn is_link(about: &fs::Metadata) -> bool {
    use std::os::windows::fs::MetadataExt;
    const REPARSE_POINT: u32 = 0x400;
    about.file_attributes() & REPARSE_POINT != 0
}
#[cfg(unix)]
fn is_link(about: &fs::Metadata) -> bool {
    about.file_type().is_symlink()
}

fn plain_name(name: &[u8], capacity: usize) -> bool {
    !name.is_empty()
        && name.len() < capacity
        && !name.starts_with(b"-")
        && !name.ends_with(b"-")
        && name.iter().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9' | b'-'))
}
fn id_valid(id: &[u8]) -> bool {
    plain_name(id, ID_BYTES)
}
/// The label as text; None when it is not allowed. Empty = no label.
fn label_text(label: &[u8]) -> Option<&str> {
    str::from_utf8(label).ok().filter(|t| t.len() < LABEL_BYTES && !t.chars().any(char::is_control))
}

/* ---- records ---- */

struct Files(Place);
impl Host for Files {
    fn read_file(&self, relative: &CStr, capacity: usize) -> Result<Vec<u8>> {
        host::save_read(&self.0.join(relative.to_bytes())?.0, capacity as u64)
    }
    fn replace_durable(&self, relative: &CStr, data: &[u8]) -> Result<()> {
        host::save_replace(&self.0.join(relative.to_bytes())?.0, data)
    }
}
fn open_store(base: Place, space: &str) -> Result<Durable> {
    Durable::new(Box::new(Files(base)), space.as_bytes(), 1, 0)
}

/// `fgo_profile_state`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    Empty = 0,
    Provisional = 1,
    Registered = 2,
    Damaged = 3,
}

/// What a store holds, judged by the record formats only.
#[derive(Clone, PartialEq)]
struct Contents {
    state: State,
    master: Master,
    issue: Ledger,
    present: u32,
    total_bytes: u64,
    hash: u64,
    problem: &'static str,
}
impl Contents {
    fn of(store: &dyn Blobs) -> Self {
        let mut c = Self {
            state: State::Empty,
            master: Master::default(),
            issue: Ledger::default(),
            present: 0,
            total_bytes: 0,
            hash: FNV_OFFSET,
            problem: "",
        };
        if let Err(problem) = c.fill(store) {
            (c.state, c.problem) = (State::Damaged, problem);
        }
        c
    }
    fn digest(&mut self, index: usize, data: &[u8]) {
        self.present |= 1u32 << index;
        self.total_bytes = self.total_bytes.wrapping_add(data.len() as u64);
        let feed = |h: &mut u64, bytes: &[u8]| {
            for &b in bytes {
                *h ^= u64::from(b);
                *h = h.wrapping_mul(FNV_PRIME);
            }
        };
        feed(&mut self.hash, &[index as u8]);
        feed(&mut self.hash, &(data.len() as u64).to_le_bytes());
        feed(&mut self.hash, data);
    }
    fn fill(&mut self, store: &dyn Blobs) -> std::result::Result<(), &'static str> {
        match Master::load(store) {
            Ok(m) => {
                self.state = if m.registration == REGISTERED { State::Registered } else { State::Provisional };
                self.master = m;
            }
            Err(Status::Unavailable) => {}
            Err(_) => return Err("the Master record does not verify"),
        }
        if store.read(local_profile::KEY, BLOB_MAX).is_err_and(|e| e != Status::Unavailable) {
            return Err("the local profile record does not verify");
        }
        self.issue = Ledger::load(store).map_err(|_| "the issue ledger does not verify")?;
        if !self.issue.belongs_to(&self.master) {
            return Err("the issue ledger names a card the Master does not own");
        }
        for (k, key) in KEYS.iter().enumerate() {
            match store.read(key, BLOB_MAX) {
                Ok(data) => self.digest(k, &data),
                Err(Status::Unavailable) => {}
                Err(_) => return Err("a local record does not verify"),
            }
        }
        Ok(())
    }
    fn has_master(&self) -> bool {
        matches!(self.state, State::Registered | State::Provisional)
    }
    fn same_as(&self, other: &Self) -> bool {
        self.state == other.state
            && self.master == other.master
            && self.issue == other.issue
            && self.present == other.present
            && self.total_bytes == other.total_bytes
            && self.hash == other.hash
    }
}

/// Copies every record that `from` holds into `to` and reads it back. Keys `from` lacks are left to the caller
/// (`restore` removes stale generation files after taking the safety backup).
fn copy_records(from: &dyn Blobs, to: &dyn Blobs) -> Result<()> {
    for key in KEYS {
        let data = match from.read(key, BLOB_MAX) {
            Ok(data) => data,
            Err(Status::Unavailable) => continue,
            Err(e) => return Err(e),
        };
        to.write(key, &data)?;
        match to.read(key, BLOB_MAX) {
            Ok(back) if back == data => {}
            Ok(_) | Err(Status::Unavailable) => return Err(Status::IoError),
            Err(e) => return Err(e),
        }
    }
    Ok(())
}
/// Removes both generation files of one key inside a durable store directory. Missing files are ignored.
fn remove_key(base: &Place, space: &str, key: &CStr) -> Result<()> {
    let key = key.to_str().map_err(|_| Status::Invalid)?;
    for index in 0..2 {
        let path = base.join(format!("arcade/{space}/blob.{key}.{index}.fgs"))?.os()?;
        match fs::remove_file(&path) {
            Ok(()) => {}
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(base.failure("remove-stale-blob", Status::IoError, &e)),
        }
    }
    Ok(())
}
/// Copies the records into `to` and checks that it then holds exactly `wanted`.
fn copy_verified(from: &dyn Blobs, wanted: &Contents, to: &dyn Blobs) -> Result<()> {
    copy_records(from, to)?;
    if Contents::of(to).same_as(wanted) { Ok(()) } else { Err(Status::IoError) }
}

/* ---- lock ---- */

/// The slot's writer lock, held as long as this value lives; the system frees it when the process dies.
pub struct Lock {
    _file: File,
}
impl Lock {
    fn acquire(dir: &Place) -> Result<Self> {
        let path = dir.join("lock")?;
        if !dir.is_directory() {
            return Err(Status::Invalid);
        }
        let mut file = Self::open(&path)?;
        /* the lock is the open file, the text is a courtesy */
        let _ = file.set_len(0).and_then(|()| writeln!(file, "{}", std::process::id()));
        Ok(Self { _file: file })
    }
    /// Write access without sharing it: a second holder cannot open the file. It is deleted with the last handle.
    #[cfg(windows)]
    fn open(path: &Place) -> Result<File> {
        use std::os::windows::fs::OpenOptionsExt;
        const SHARE_READ: u32 = 1;
        const DELETE_ON_CLOSE: u32 = 0x0400_0000;
        const HELD: [Option<i32>; 3] = [Some(5), Some(32), Some(33)]; /* access denied, sharing and lock violations */
        let mut how = OpenOptions::new();
        how.read(true).write(true).create(true).truncate(false).share_mode(SHARE_READ).custom_flags(DELETE_ON_CLOSE);
        how.open(path.os()?).map_err(|e| if HELD.contains(&e.raw_os_error()) { Status::Unavailable } else { Status::IoError })
    }
    /// The file stays when the lock ends: deleting it could let two processes lock two different files of that name.
    #[cfg(unix)]
    fn open(path: &Place) -> Result<File> {
        use std::{fs::TryLockError, os::unix::fs::OpenOptionsExt};
        const NO_FOLLOW: i32 = if cfg!(fgo_ps5) { 0x100 } else if cfg!(target_arch = "aarch64") { 0o100000 } else { 0o400000 };
        let failure = |operation: &str, status, e: &std::io::Error| path.failure(operation, status, e);
        let mut how = OpenOptions::new();
        how.read(true).write(true).create(true).truncate(false).mode(0o600).custom_flags(NO_FOLLOW);
        let file = how.open(path.os()?).map_err(|e| failure("open-profile-lock", Status::IoError, &e))?;
        if !file.metadata().map_err(|e| failure("fstat-profile-lock", Status::IoError, &e))?.is_file() {
            return Err(failure("require-lock-file", Status::Invalid, &std::io::Error::from_raw_os_error(22)));
        }
        file.try_lock().map_err(|e| match e {
            TryLockError::WouldBlock => failure("flock-profile-lock", Status::Unavailable, &std::io::Error::from_raw_os_error(11)),
            TryLockError::Error(e) => failure("flock-profile-lock", Status::IoError, &e),
        })?;
        Ok(file)
    }
}

/* ---- profile.meta ---- */

/// The launcher's own notes on a slot, never read by the game. Unknown lines are ignored.
#[derive(Default)]
struct Meta {
    label: String,
    created: u64,
    last_played: u64,
    play_seconds: u64,
}
impl Meta {
    const FILE: &str = "profile.meta";
    const MAX: usize = 511;

    fn read(dir: &Place) -> Self {
        let mut m = Self::default();
        let Ok(text) = dir.join(Self::FILE).and_then(|p| host::save_read(&p.0, Self::MAX as u64)) else { return m };
        /* leading digits, as strtoull reads them */
        let number = |b: &[u8]| b.trim_ascii_start().iter().map_while(|c| (*c as char).to_digit(10)).fold(0u64, |n, d| n.saturating_mul(10).saturating_add(d.into()));
        for line in text.split(|&c| c == 0).next().unwrap_or_default().split(|&c| c == b'\n') {
            if let Some(label) = line.strip_prefix(b"label=") {
                m.label = label_text(label).map_or(m.label, str::to_owned);
            } else if let Some(n) = line.strip_prefix(b"created=") {
                m.created = number(n);
            } else if let Some(n) = line.strip_prefix(b"last_played=") {
                m.last_played = number(n);
            } else if let Some(n) = line.strip_prefix(b"play_seconds=") {
                m.play_seconds = number(n);
            }
        }
        m
    }
    fn write(&self, dir: &Place) -> Result<()> {
        let mut text = format!("version=1\nlabel={}\ncreated={}\n", self.label, self.created);
        if self.last_played != 0 || self.play_seconds != 0 {
            text += &format!("last_played={}\nplay_seconds={}\n", self.last_played, self.play_seconds);
        }
        host::save_replace(&dir.join(Self::FILE)?.0, text.as_bytes())
    }
}

/* ---- slots ---- */

/// `fgo_profile_info`. Texts end with a NUL.
#[repr(C)]
#[derive(Clone)]
pub struct Info {
    id: [u8; ID_BYTES],
    label: [u8; LABEL_BYTES],
    created_unix: u64,
    state: State,
    master_name: [u8; NAME_BYTES + 1],
    gender: u8,
    card_count: u16,
    issued_count: u16,
    zero: u16,
    recovered_records: u32,
    in_use: u8,
    problem: [u8; 128],
    zero_problem: [u8; 7],
    last_played_unix: u64,
    play_seconds: u64,
}
impl Info {
    fn string(text: &[u8]) -> &str {
        CStr::from_bytes_until_nul(text).ok().and_then(|t| t.to_str().ok()).unwrap_or_default()
    }
    pub fn id(&self) -> &str {
        Self::string(&self.id)
    }
    pub fn label(&self) -> &str {
        Self::string(&self.label)
    }
    /// The name the game registered.
    pub fn name(&self) -> &str {
        Self::string(&self.master_name)
    }
    pub fn state(&self) -> State {
        self.state
    }
    /// What is wrong with a damaged slot.
    pub fn problem(&self) -> &str {
        Self::string(&self.problem)
    }
    pub fn cards(&self) -> u16 {
        self.card_count
    }
    pub fn issued(&self) -> u16 {
        self.issued_count
    }
    pub fn created(&self) -> u64 {
        self.created_unix
    }
    /// A game is running on it.
    pub fn in_use(&self) -> bool {
        self.in_use != 0
    }
    /// Seconds since 1970; 0: never.
    pub fn last_played(&self) -> u64 {
        self.last_played_unix
    }
    /// In seconds.
    pub fn play_time(&self) -> u64 {
        self.play_seconds
    }
    /// Records read from their older generation.
    pub fn recovered(&self) -> u32 {
        self.recovered_records
    }
}
/// `text` cut to fit, with its NUL.
fn text<const N: usize>(text: &[u8]) -> [u8; N] {
    let mut out = [0; N];
    let n = text.len().min(N - 1);
    out[..n].copy_from_slice(&text[..n]);
    out
}

struct Slot {
    dir: Place,
}
impl Slot {
    /// The place of a slot, which need not exist.
    fn at(root: &CStr, id: &[u8]) -> Result<Self> {
        if !id_valid(id) {
            return Err(Status::Invalid);
        }
        Ok(Self { dir: Place::root(root)?.join(id)? })
    }
    fn existing(self) -> Result<Self> {
        if self.dir.is_directory() { Ok(self) } else { Err(Status::Unavailable) }
    }
    fn save(&self) -> Result<Durable> {
        open_store(self.dir.join("save")?, SLOT_STORE)
    }
    fn backup_place(&self, name: &[u8]) -> Result<Place> {
        if !plain_name(name, BACKUP_BYTES) {
            return Err(Status::Invalid);
        }
        self.dir.join("backups")?.join(name)
    }

    fn create(root: &CStr, label: &str, entropy: u64, now: u64) -> Result<(Self, String)> {
        let id = format!("m-{:012x}", entropy & 0xffff_ffff_ffff);
        let slot = Self::at(root, id.as_bytes())?;
        if slot.dir.is_directory() {
            return Err(Status::Unavailable);
        }
        slot.dir.join("save")?.make_directory()?;
        let meta = Meta { label: label.to_owned(), created: now, ..Meta::default() };
        meta.write(&slot.dir).inspect_err(|_| slot.dir.remove_tree())?;
        Ok((slot, id))
    }

    fn inspect(&self, id: &[u8]) -> Info {
        let meta = Meta::read(&self.dir);
        let mut info = Info {
            id: text(id),
            label: text(meta.label.as_bytes()),
            created_unix: meta.created,
            state: State::Damaged,
            master_name: [0; NAME_BYTES + 1],
            gender: 0,
            card_count: 0,
            issued_count: 0,
            zero: 0,
            recovered_records: 0,
            in_use: 0,
            problem: text(b"the save store cannot be opened"),
            zero_problem: [0; 7],
            last_played_unix: meta.last_played,
            play_seconds: meta.play_seconds,
        };
        let Ok(store) = self.save() else { return info };
        let held = Contents::of(&store);
        (info.state, info.problem) = (held.state, text(held.problem.as_bytes()));
        if held.has_master() {
            info.master_name = text(held.master.name());
            (info.gender, info.card_count, info.issued_count) = (held.master.gender, held.master.card_count, held.issue.count);
        }
        info.recovered_records = store.stats().map_or(0, |s| s.recovered as u32);
        info.in_use = matches!(Lock::acquire(&self.dir), Err(Status::Unavailable)).into();
        info
    }

    fn change_meta(&self, change: impl FnOnce(&mut Meta)) -> Result<()> {
        let mut meta = Meta::read(&self.dir);
        change(&mut meta);
        meta.write(&self.dir)
    }
    fn note_session(&self, started: u64, seconds: u64) -> Result<()> {
        self.change_meta(|m| {
            m.last_played = m.last_played.max(started);
            m.play_seconds = m.play_seconds.wrapping_add(seconds);
        })
    }

    fn backups(&self) -> Result<Vec<String>> {
        let place = self.dir.join("backups")?;
        if !place.is_directory() {
            return Ok(Vec::new());
        }
        Ok(place.entries()?.into_iter().filter(|(name, directory)| *directory && plain_name(name.as_bytes(), BACKUP_BYTES)).map(|(name, _)| name).collect())
    }
    /// The newest backup verifies and holds exactly `now`.
    fn newest_backup_is(&self, now: &Contents) -> bool {
        let newest = self.backups().ok().and_then(|names| names.into_iter().max());
        newest.and_then(|n| self.backup_place(n.as_bytes()).ok()).and_then(|p| open_store(p, SLOT_STORE).ok()).is_some_and(|s| Contents::of(&s).same_as(now))
    }
    /// A verified copy of the records, by one who holds the lock. None: nothing changed since the newest (`only_changed`).
    fn backup(&self, tag: &str, now: u64, only_changed: bool) -> Result<Option<String>> {
        if tag.len() > 16 || !tag.bytes().all(|c| matches!(c, b'a'..=b'z' | b'0'..=b'9')) {
            return Err(Status::Invalid);
        }
        let live = self.save()?;
        let held = Contents::of(&live);
        match held.state {
            State::Empty => return Err(Status::Unavailable),
            State::Damaged => return Err(Status::Invalid),
            _ if only_changed && self.newest_backup_is(&held) => return Ok(None),
            _ => {}
        }
        let base = if tag.is_empty() { stamp(now) } else { format!("{}-{tag}", stamp(now)) };
        let (name, place) = free_name(&self.dir.join("backups")?, &base, 1000)?;
        place.make_directory().and_then(|()| copy_verified(&live, &held, &open_store(place.clone(), SLOT_STORE)?)).inspect_err(|_| place.remove_tree())?;
        Ok(Some(name))
    }

    /// Puts a backup's records in place of the slot's, which are backed up first; that name goes to `safety`.
    /// Keys absent from the backup are removed from the live save after the safety backup is written.
    fn restore(&self, source: Place, now: u64, safety: &mut String) -> Result<()> {
        if !source.is_directory() {
            return Err(Status::Unavailable);
        }
        let _lock = Lock::acquire(&self.dir)?;
        let from = open_store(source, SLOT_STORE)?;
        let wanted = Contents::of(&from);
        if !wanted.has_master() {
            return Err(Status::Invalid);
        }
        let save_dir = self.dir.join("save")?;
        let live = open_store(save_dir.clone(), SLOT_STORE)?;
        match Contents::of(&live).state {
            State::Damaged => return Err(Status::Invalid),
            State::Empty => {}
            _ => *safety = self.backup("prerestore", now, false)?.unwrap_or_default(),
        }
        copy_records(&from, &live)?;
        for (k, key) in KEYS.iter().enumerate() {
            if wanted.present & (1u32 << k) == 0 {
                remove_key(&save_dir, SLOT_STORE, key)?;
            }
        }
        if Contents::of(&live).same_as(&wanted) { Ok(()) } else { Err(Status::IoError) }
    }

    /// A new slot with the records of `source`, a registered Master; removed again if anything fails.
    fn create_from(root: &CStr, source: Place, space: &str, label: &str, entropy: u64, now: u64) -> Result<String> {
        if !source.is_directory() {
            return Err(Status::Unavailable);
        }
        let from = open_store(source, space)?;
        let wanted = Contents::of(&from);
        match wanted.state {
            State::Registered => {}
            State::Damaged => return Err(Status::Invalid),
            _ => return Err(Status::Unavailable),
        }
        let (slot, id) = Self::create(root, label, entropy, now)?;
        let fill = || {
            let _lock = Lock::acquire(&slot.dir)?;
            copy_verified(&from, &wanted, &slot.save()?)
        };
        /* the lock is free again before the directory is removed */
        fill().inspect_err(|_| slot.dir.remove_tree())?;
        Ok(id)
    }

    /// Moves the slot to `.deleted`; its new place.
    fn archive(self, root: &CStr, id: &str, now: u64) -> Result<Place> {
        let trash = Place::root(root)?.join(".deleted")?;
        drop(Lock::acquire(&self.dir)?); /* refused while a game holds it */
        trash.make_directory()?;
        let (_, place) = free_name(&trash, &format!("{id}-{}", stamp(now)), 100)?;
        fs::rename(self.dir.os()?, place.os()?).map_err(|e| self.dir.failure("archive-profile", Status::IoError, &e))?;
        Ok(place)
    }
}

/// `base`, or `base-2`, `base-3`... below `limit`: the first that is no directory yet.
fn free_name(parent: &Place, base: &str, limit: u32) -> Result<(String, Place)> {
    for n in 1..limit {
        let name = if n == 1 { base.to_owned() } else { format!("{base}-{n}") };
        let place = parent.join(&name)?;
        if !place.is_directory() {
            return Ok((name, place));
        }
    }
    Err(Status::Unavailable)
}

/// UTC "YYYYMMDD-HHMMSS".
fn stamp(unix: u64) -> String {
    const YEAR_10000: u64 = 253_402_300_800;
    let unix = if unix < YEAR_10000 { unix } else { 0 };
    let (days, s) = (unix / 86400, unix % 86400);
    /* days to a date, counted from 1 March of year 0 (Howard Hinnant's civil_from_days) */
    let z = days + 719_468;
    let (era, doe) = (z / 146_097, z % 146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let (day, month) = (doy - (153 * mp + 2) / 5 + 1, if mp < 10 { mp + 3 } else { mp - 9 });
    let year = yoe + era * 400 + u64::from(month <= 2);
    format!("{year:04}{month:02}{day:02}-{:02}{:02}{:02}", s / 3600, s / 60 % 60, s % 60)
}

/// Every slot of a root, oldest first, and how many there are: only the first `capacity` found are looked into.
fn list(root: &CStr, capacity: usize) -> Result<(Vec<Info>, usize)> {
    let base = Place::root(root).map_err(|_| Status::Invalid)?;
    if !base.is_directory() {
        return Ok((Vec::new(), 0));
    }
    let named = |(name, directory): (String, bool)| if directory && id_valid(name.as_bytes()) { Some((base.join(&name).ok()?, name)) } else { None };
    let slots: Vec<_> = base.entries()?.into_iter().filter_map(named).collect();
    let mut found: Vec<Info> = slots.iter().take(capacity).map(|(dir, name)| Slot { dir: dir.clone() }.inspect(name.as_bytes())).collect();
    found.sort_by_key(|i| (i.created_unix, i.id));
    Ok((found, slots.len()))
}

/// The slots of one profiles directory, for Rust callers (the launcher and `fgo-profiles`).
pub struct Profiles {
    root: CString,
}
impl Profiles {
    /// `root` is absolute.
    pub fn at(root: &str) -> Result<Self> {
        CString::new(root).map(|root| Self { root }).map_err(|_| Status::Invalid)
    }
    fn slot(&self, id: &str) -> Result<Slot> {
        Slot::at(&self.root, id.as_bytes())?.existing()
    }
    pub fn root(&self) -> &CStr {
        &self.root
    }
    /// Whether a slot can have this id at all.
    pub fn names(&self, id: &str) -> bool {
        Slot::at(&self.root, id.as_bytes()).is_ok()
    }
    /// The slot's records for writing, and the lock to hold as long as they are in use.
    pub fn open(&self, id: &str) -> Result<(Lock, Durable)> {
        let slot = self.slot(id)?;
        let lock = Lock::acquire(&slot.dir)?;
        Ok((lock, slot.save()?))
    }
    /// A session's start, then its length.
    pub fn note_session(&self, id: &str, started: u64, seconds: u64) -> Result<()> {
        self.slot(id)?.note_session(started, seconds)
    }
    /// Oldest first.
    pub fn list(&self) -> Result<Vec<Info>> {
        list(&self.root, usize::MAX).map(|(found, _)| found)
    }
    pub fn inspect(&self, id: &str) -> Result<Info> {
        self.slot(id).map(|s| s.inspect(id.as_bytes()))
    }
    /// The slot's directory, as the game takes it.
    pub fn path(&self, id: &str) -> Result<PathBuf> {
        self.slot(id)?.dir.os()
    }
    /// A new, empty slot; its id. Unavailable: the id made from `entropy` exists.
    pub fn create(&self, label: &str, entropy: u64, now: u64) -> Result<String> {
        Slot::create(&self.root, label_text(label.as_bytes()).ok_or(Status::Invalid)?, entropy, now).map(|(_, id)| id)
    }
    pub fn set_label(&self, id: &str, label: &str) -> Result<()> {
        let label = label_text(label.as_bytes()).ok_or(Status::Invalid)?;
        self.slot(id)?.change_meta(|m| m.label = label.to_owned())
    }
    /// The new backup's name. None: `only_changed`, and the newest backup holds the same records.
    pub fn backup(&self, id: &str, tag: &str, now: u64, only_changed: bool) -> Result<Option<String>> {
        let slot = self.slot(id)?;
        let _lock = Lock::acquire(&slot.dir)?;
        slot.backup(tag, now, only_changed)
    }
    /// Oldest first.
    pub fn backups(&self, id: &str) -> Result<Vec<String>> {
        let mut names = self.slot(id)?.backups()?;
        names.sort();
        Ok(names)
    }
    /// The current save is backed up first; that backup's name (or "") goes to `safety`, also when the restore then fails.
    pub fn restore(&self, id: &str, backup: &str, now: u64, safety: &mut String) -> Result<()> {
        let slot = self.slot(id)?;
        slot.restore(slot.backup_place(backup.as_bytes())?, now, safety)
    }
    /// A backup into a new slot; its id.
    pub fn restore_new(&self, id: &str, backup: &str, label: &str, entropy: u64, now: u64) -> Result<String> {
        /* the slot itself may be damaged */
        let source = Slot::at(&self.root, id.as_bytes())?.backup_place(backup.as_bytes())?;
        Slot::create_from(&self.root, source, SLOT_STORE, label_text(label.as_bytes()).ok_or(Status::Invalid)?, entropy, now)
    }
    /// The Master of a developer session's `state` directory into a new slot; its id.
    pub fn import(&self, state: &str, label: &str, entropy: u64, now: u64) -> Result<String> {
        let source = host::root(state.as_bytes()).map(Place)?;
        Slot::create_from(&self.root, source, SESSION_STORE, label_text(label.as_bytes()).ok_or(Status::Invalid)?, entropy, now)
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::{arcade_storage::Stats, arcade_storage::ffi::interface, blob::ArcadeStorage};
    use std::ffi::{c_char, c_int};

    /// A C string, or None for null.
    ///
    /// # Safety
    /// `p` is null or a C string that lives for `'a`.
    unsafe fn string<'a>(p: *const c_char) -> Option<&'a CStr> {
        // SAFETY: the caller's promise.
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) })
    }
    unsafe fn slot(root: *const c_char, id: *const c_char) -> Result<Slot> {
        // SAFETY: C strings or null, from the exported functions.
        let (root, id) = unsafe { (string(root).ok_or(Status::Invalid)?, string(id).ok_or(Status::Invalid)?) };
        Slot::at(root, id.to_bytes())
    }
    /// A label argument; null is "".
    unsafe fn label<'a>(p: *const c_char) -> Result<&'a str> {
        // SAFETY: a C string or null, from the exported functions.
        label_text(unsafe { string(p) }.unwrap_or_default().to_bytes()).ok_or(Status::Invalid)
    }
    /// Copies a text that is known to fit, with its NUL.
    unsafe fn put(text: &[u8], out: *mut c_char) {
        // SAFETY: the buffer sizes in the header are larger than any text made here.
        unsafe {
            std::ptr::copy_nonoverlapping(text.as_ptr(), out.cast(), text.len());
            out.add(text.len()).write(0);
        }
    }

    /// # Safety
    /// Every function here: texts are null or C strings, results are null or writable with the size the header names.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_id_valid(id: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { string(id) }.is_some_and(|id| id_valid(id.to_bytes())).into()
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_label_valid(text: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { string(text) }.is_some_and(|t| label_text(t.to_bytes()).is_some()).into()
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_dir(root: *const c_char, id: *const c_char, out: *mut c_char) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { slot(root, id).map(|s| put(&s.dir.0, out)).map_err(|_| Status::Invalid).into() }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`; `out` holds `capacity` entries.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_list(root: *const c_char, out: *mut Info, capacity: u32, count: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(root) = string(root).filter(|_| !count.is_null() && (capacity == 0 || !out.is_null())) else { return Status::Invalid };
            let (found, all) = match list(root, capacity as usize) {
                Ok(found) => found,
                Err(e) => return e,
            };
            for (i, info) in found.into_iter().enumerate() {
                out.add(i).write(info);
            }
            count.write(all as u32);
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_inspect(root: *const c_char, id: *const c_char, out: *mut Info) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if out.is_null() {
                return Status::Invalid;
            }
            slot(root, id).map_err(|_| Status::Invalid).and_then(Slot::existing).map(|s| out.write(s.inspect(CStr::from_ptr(id).to_bytes()))).into()
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_create(root: *const c_char, text: *const c_char, entropy: u64, now: u64, id_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(root), Ok(label), false) = (string(root), label(text), id_out.is_null()) else { return Status::Invalid };
            Slot::create(root, label, entropy, now).map(|(_, id)| put(id.as_bytes(), id_out)).into()
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_set_label(root: *const c_char, id: *const c_char, text: *const c_char) -> Status {
        // SAFETY: the caller's promise.
        let (slot, label) = unsafe { (slot(root, id), label(text)) };
        match (slot, label) {
            (Ok(s), Ok(label)) if !text.is_null() => s.existing().and_then(|s| s.change_meta(|m| m.label = label.to_owned())).into(),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_note_session(root: *const c_char, id: *const c_char, started: u64, seconds: u64) -> Status {
        // SAFETY: the caller's promise.
        let Ok(slot) = (unsafe { slot(root, id) }) else { return Status::Invalid };
        slot.existing().and_then(|s| s.note_session(started, seconds)).into()
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_archive(root: *const c_char, id: *const c_char, now: u64, name_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(slot), false) = (slot(root, id), name_out.is_null()) else { return Status::Invalid };
            name_out.write(0);
            let (root, id) = (CStr::from_ptr(root), CStr::from_ptr(id).to_str().unwrap_or_default());
            slot.existing().and_then(|s| s.archive(root, id, now)).map(|p| put(&p.0, name_out)).into()
        }
    }

    unsafe fn backup(root: *const c_char, id: *const c_char, tag: *const c_char, now: u64, only_changed: bool, name_out: *mut c_char) -> Status {
        // SAFETY: the promise of the two functions below.
        unsafe {
            let (Ok(slot), false) = (slot(root, id), name_out.is_null()) else { return Status::Invalid };
            name_out.write(0);
            let run = || {
                let slot = slot.existing()?;
                let _lock = Lock::acquire(&slot.dir)?;
                let tag = string(tag).unwrap_or_default().to_str().map_err(|_| Status::Invalid)?;
                slot.backup(tag, now, only_changed)
            };
            run().map(|name| put(name.unwrap_or_default().as_bytes(), name_out)).into()
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_backup(root: *const c_char, id: *const c_char, tag: *const c_char, now: u64, name_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe { backup(root, id, tag, now, false, name_out) }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_backup_changed(root: *const c_char, id: *const c_char, tag: *const c_char, now: u64, name_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe { backup(root, id, tag, now, true, name_out) }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`; `names` holds `capacity` names.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_backup_list(root: *const c_char, id: *const c_char, names: *mut [u8; BACKUP_BYTES], capacity: u32, count: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(slot), false) = (slot(root, id), count.is_null() || (capacity != 0 && names.is_null())) else { return Status::Invalid };
            count.write(0);
            let found = slot.existing().and_then(|s| s.backups());
            found
                .map(|mut found| {
                    let all = found.len();
                    found.truncate(capacity as usize);
                    found.sort();
                    for (i, name) in found.iter().enumerate() {
                        names.add(i).write(text(name.as_bytes()));
                    }
                    count.write(all as u32);
                })
                .into()
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_restore(root: *const c_char, id: *const c_char, name: *const c_char, now: u64, safety_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(slot), false) = (slot(root, id), safety_out.is_null()) else { return Status::Invalid };
            let Ok(source) = slot.backup_place(string(name).unwrap_or_default().to_bytes()) else { return Status::Invalid };
            let mut safety = String::new();
            let result = slot.existing().and_then(|s| s.restore(source, now, &mut safety));
            put(safety.as_bytes(), safety_out); /* also after a failure: it names what to go back to */
            result.into()
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_restore_new(root: *const c_char, id: *const c_char, name: *const c_char, text: *const c_char, entropy: u64, now: u64, id_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Ok(slot), false) = (slot(root, id), id_out.is_null()) else { return Status::Invalid };
            let Ok(source) = slot.backup_place(string(name).unwrap_or_default().to_bytes()) else { return Status::Invalid };
            new_slot(root, source, SLOT_STORE, text, entropy, now, id_out)
        }
    }
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_import(root: *const c_char, state_dir: *const c_char, text: *const c_char, entropy: u64, now: u64, id_out: *mut c_char) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(Ok(source)), false) = (string(state_dir).map(Place::root), id_out.is_null()) else { return Status::Invalid };
            new_slot(root, source, SESSION_STORE, text, entropy, now, id_out)
        }
    }
    unsafe fn new_slot(root: *const c_char, source: Place, space: &str, text: *const c_char, entropy: u64, now: u64, id_out: *mut c_char) -> Status {
        // SAFETY: the promise of the two functions above.
        unsafe {
            id_out.write(0);
            let (Some(root), Ok(label)) = (string(root), label(text)) else { return Status::Invalid };
            Slot::create_from(root, source, space, label, entropy, now).map(|id| put(id.as_bytes(), id_out)).into()
        }
    }

    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_lock_acquire(dir: *const c_char, out: *mut *mut Lock) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(Ok(dir)), false) = (string(dir).map(Place::root), out.is_null()) else { return Status::Invalid };
            Lock::acquire(&dir).map(|l| out.write(Box::into_raw(Box::new(l)))).into()
        }
    }
    /// # Safety
    /// `l` is null or from `fgo_profile_lock_acquire`, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_lock_release(l: *mut Lock) {
        if !l.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(l) });
        }
    }

    /// `fgo_profile_storage` is the store itself. `out` borrows it.
    ///
    /// # Safety
    /// See `fgo_profile_id_valid`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_storage_open(dir: *const c_char, owner: *mut *mut Durable, out: *mut ArcadeStorage) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(Ok(dir)) = string(dir).map(Place::root) else { return Status::Invalid };
            if !dir.is_directory() {
                return Status::Unavailable;
            }
            if owner.is_null() || out.is_null() {
                return Status::Invalid;
            }
            Slot { dir }
                .save()
                .map(|store| {
                    let store = Box::new(store);
                    out.write(interface(&store));
                    owner.write(Box::into_raw(store));
                })
                .into()
        }
    }
    /// # Safety
    /// `s` is null or an open store, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_storage_stats(s: *const Durable, out: *mut Stats) -> Status {
        // SAFETY: the same promise.
        unsafe { crate::arcade_storage::ffi::fgo_arcade_durable_stats_get(s, out) }
    }
    /// # Safety
    /// `s` is null or an open store, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_profile_storage_close(s: *mut Durable) {
        // SAFETY: the same promise.
        unsafe { crate::arcade_storage::ffi::fgo_arcade_durable_destroy(s) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::local_growth::Growth;
    use crate::local_master::Card;
    use crate::local_quest::Record;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn scratch_dir(tag: &str) -> PathBuf {
        let nanos = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let dir = std::env::temp_dir().join(format!("fgo-profile-store-{tag}-{}-{nanos}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn make_registered(store: &dyn Blobs) {
        let mut m = Master { gender: 0, registration: REGISTERED, ..Master::default() };
        m.name[..4].copy_from_slice(b"Test");
        m.add_cards(&[Card { word0: 1, word1: 0 }]).unwrap();
        m.save(store).unwrap();
    }

    #[test]
    fn chapter_preserved_non_card_changes_backup_and_restore_clears_stale_blobs() {
        let base = scratch_dir("saves");
        let profiles_dir = base.join("profiles");
        fs::create_dir_all(&profiles_dir).unwrap();
        let profiles = Profiles::at(profiles_dir.to_str().unwrap()).unwrap();
        let now = 1_791_849_600u64;

        // 1. Create slot with Master only (no growth, no quest, no chapter, no issue).
        let id = profiles.create("Main", 0x1111_2222_3333, now).unwrap();
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            make_registered(&store);
        }
        let b_base = profiles.backup(&id, "base", now, false).unwrap().unwrap();
        assert_eq!(profiles.backup(&id, "auto", now + 1, true).unwrap(), None);

        // 2. Changing growth.local without changing cards triggers only_changed backup.
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            let g = Growth { qp: 12345, ..Growth::default() };
            local_growth::put(&store, &g).unwrap();
        }
        let b_growth = profiles.backup(&id, "auto", now + 2, true).unwrap();
        assert!(b_growth.is_some(), "growth.local change must trigger backup");
        assert_eq!(profiles.backup(&id, "auto", now + 3, true).unwrap(), None);

        // 3. Changing quest.local without changing cards triggers only_changed backup.
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            let r = Record { singularity_id: 1, quest_id: 42, is_opened: 1, best_result: 0, ..Record::default() };
            local_quest::put(&store, &[r]).unwrap();
        }
        let b_quest = profiles.backup(&id, "auto", now + 4, true).unwrap();
        assert!(b_quest.is_some(), "quest.local change must trigger backup");
        assert_eq!(profiles.backup(&id, "auto", now + 5, true).unwrap(), None);

        // 4. Changing chapter.local triggers backup and is preserved across backup/restore.
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            local_chapter::skip(&store, 3).unwrap();
            assert_eq!(local_issue::confirm(&store, Card { word0: 1, word1: 0 }), (Status::Ok, local_issue::Outcome::Recorded));
        }
        let b_chap = profiles.backup(&id, "chap", now + 6, true).unwrap().expect("chapter.local change must trigger backup");
        assert_eq!(profiles.backup(&id, "auto", now + 7, true).unwrap(), None);

        // 5. Restoring older backup without growth/quest/chapter/issue clears those stale blobs (both generations).
        let mut safety = String::new();
        profiles.restore(&id, &b_base, now + 8, &mut safety).unwrap();
        assert!(!safety.is_empty());
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            assert_eq!(store.read(local_growth::KEY, BLOB_MAX), Err(Status::Unavailable));
            assert_eq!(store.read(local_quest::KEY, BLOB_MAX), Err(Status::Unavailable));
            assert_eq!(local_chapter::skipped(&store), Ok(None));
            assert_eq!(store.read(local_issue::KEY, BLOB_MAX), Err(Status::Unavailable));
        }
        let save_blobs = profiles_dir.join(&id).join("save/arcade/master");
        for stale in ["growth.local", "quest.local", "chapter.local", "issue.local"] {
            for idx in 0..2 {
                assert!(!save_blobs.join(format!("blob.{stale}.{idx}.fgs")).exists(), "stale {stale}.{idx} must be removed");
            }
        }

        // 6. Restoring the chapter backup brings growth, quest, chapter, and issue back.
        let mut safety2 = String::new();
        profiles.restore(&id, &b_chap, now + 9, &mut safety2).unwrap();
        {
            let (_lock, store) = profiles.open(&id).unwrap();
            assert_eq!(local_growth::load(&store).unwrap().qp, 12345);
            assert_eq!(local_quest::load(&store).unwrap().len(), 1);
            assert_eq!(local_chapter::skipped(&store), Ok(Some(3)));
            assert_eq!(Ledger::load(&store).unwrap().count, 1);
        }

        // 7. Import preserves chapter.local.
        let session_dir = base.join("session");
        fs::create_dir_all(&session_dir).unwrap();
        {
            let session = open_store(Place(session_dir.to_str().unwrap().as_bytes().to_vec()), SESSION_STORE).unwrap();
            make_registered(&session);
            local_chapter::skip(&session, 5).unwrap();
        }
        let imported = profiles.import(session_dir.to_str().unwrap(), "Imported", 0x4444_5555_6666, now + 10).unwrap();
        {
            let (_lock, store) = profiles.open(&imported).unwrap();
            assert_eq!(local_chapter::skipped(&store), Ok(Some(5)));
        }

        let _ = fs::remove_dir_all(&base);
    }
}
