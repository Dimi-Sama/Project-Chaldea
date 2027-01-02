//! Master slots, through the runtime's own store (`src/runtime-rs/src/profile_store.rs`): the save format, its verification
//! and its locks stay in one tested place.
use fgo_runtime_rs::{
    Status,
    arcade_storage::{Durable, Host},
    blob::Blobs,
    card_box, host, local_chapter, local_growth, local_issue, local_master, local_play,
    local_present, local_profile, local_quest, local_sortie,
    profile_store::{Info, Profiles},
};
use std::{
    ffi::CStr,
    fs,
    path::{Path, PathBuf},
    time::{SystemTime, UNIX_EPOCH},
};

pub use fgo_runtime_rs::profile_store::State;

#[derive(Clone, Debug, PartialEq)]
pub struct Master {
    pub id: String,
    pub state: State,
    pub name: String,
    pub label: String,
    pub cards: u32,
    pub created: u64,
    pub last_played: u64,
    pub play_seconds: u64,
    pub in_use: bool,
    pub problem: String,
}
impl Master {
    fn of(i: &Info) -> Self {
        Self {
            id: i.id().into(),
            state: i.state(),
            name: i.name().into(),
            label: i.label().into(),
            cards: i.cards().into(),
            created: i.created(),
            last_played: i.last_played(),
            play_seconds: i.play_time(),
            in_use: i.in_use(),
            problem: i.problem().into(),
        }
    }
}

/// Human-friendly play time (`"2h 15m"`, `"45m"`, `"< 1m"`, or `""` when 0).
pub fn format_play_time(seconds: u64) -> String {
    if seconds == 0 {
        String::new()
    } else if seconds < 60 {
        "< 1m".into()
    } else if seconds < 3600 {
        format!("{}m", seconds / 60)
    } else {
        format!("{}h {}m", seconds / 3600, (seconds % 3600) / 60)
    }
}

fn copy_dir_recursive(src: &Path, dst: &Path) -> Result<(), String> {
    fs::create_dir_all(dst).map_err(|e| format!("create {}: {e}", dst.display()))?;
    for entry in fs::read_dir(src).map_err(|e| format!("read {}: {e}", src.display()))? {
        let entry = entry.map_err(|e| format!("read {}: {e}", src.display()))?;
        let file_type = entry.file_type().map_err(|e| format!("stat {}: {e}", entry.path().display()))?;
        let from = entry.path();
        let to = dst.join(entry.file_name());
        if file_type.is_dir() {
            copy_dir_recursive(&from, &to)?;
        } else if file_type.is_file() {
            fs::copy(&from, &to).map_err(|e| format!("copy {} -> {}: {e}", from.display(), to.display()))?;
        }
    }
    Ok(())
}

fn unique_export_dir(dest_dir: &Path, base: &str) -> Result<PathBuf, String> {
    for n in 1..1000u32 {
        let name = if n == 1 { base.to_owned() } else { format!("{base}-{n}") };
        let path = dest_dir.join(name);
        if !path.exists() {
            return Ok(path);
        }
    }
    Err(format!("export: could not pick a free directory in {}", dest_dir.display()))
}

/// The slots of a directory given by the user, which may be relative.
pub fn profiles(root: &str) -> Result<Profiles, String> {
    let absolute = std::path::absolute(root).ok().and_then(|p| p.into_os_string().into_string().ok());
    absolute.and_then(|p| Profiles::at(&p).ok()).ok_or_else(|| format!("bad profiles root \"{root}\""))
}
pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs()
}
fn entropy(salt: u64) -> u64 {
    let nanos = SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_nanos();
    let mut x = (nanos as u64) ^ ((nanos >> 64) as u64).rotate_left(17) ^ (u64::from(std::process::id()) << 32) ^ salt.wrapping_mul(0x9e37_79b9_7f4a_7c15);
    x = (x ^ (x >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    x = (x ^ (x >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    x ^ (x >> 31)
}
/// Why the store said no.
pub fn refusal(what: &str, status: Status) -> String {
    match status {
        Status::Unavailable => format!("{what}: not available (no such slot or backup, nothing to copy, an id that exists already, or the slot is in use by a running game)"),
        Status::Invalid => format!("{what}: refused (a bad name or path, or records that do not verify; nothing was overwritten)"),
        other => format!("{what}: failed with status {} (a file operation failed; the destination was left as it was or removed)", other as u32),
    }
}
/// The message for a slot that a running game holds.
pub fn busy(slots: &Profiles, what: &str, id: &str) -> Option<String> {
    slots.inspect(id).is_ok_and(|i| i.in_use()).then(|| format!("{what}: slot {id} is in use by a running game"))
}

#[derive(Clone, Debug)]
pub struct Store {
    pub root: String,
}
impl Store {
    pub fn list(&self) -> Result<Vec<Master>, String> {
        if !Path::new(&self.root).is_dir() {
            return Ok(Vec::new());
        }
        Ok(profiles(&self.root)?.list().map_err(|e| refusal("list", e))?.iter().map(Master::of).collect())
    }
    pub fn set_label(&self, id: &str, label: &str) -> Result<(), String> {
        profiles(&self.root)?.set_label(id, label.trim()).map_err(|e| refusal("label", e))
    }
    /// The new backup's name.
    pub fn backup(&self, id: &str) -> Result<String, String> {
        let slots = profiles(&self.root)?;
        busy(&slots, "backup", id).map_or(Ok(()), Err)?;
        slots.backup(id, "manual", now(), false).map(Option::unwrap_or_default).map_err(|e| refusal("backup", e))
    }
    /// Newest first.
    pub fn backups(&self, id: &str) -> Result<Vec<String>, String> {
        let mut names = profiles(&self.root)?.backups(id).map_err(|e| refusal("backups", e))?;
        names.reverse();
        Ok(names)
    }
    /// Restores a backup in place (backing up the current save first), or into a new slot when the slot is damaged
    /// (returning `Some(new_id)` in that case).
    pub fn restore(&self, id: &str, backup: &str) -> Result<Option<String>, String> {
        let slots = profiles(&self.root)?;
        busy(&slots, "restore", id).map_or(Ok(()), Err)?;
        if let Ok(info) = slots.inspect(id)
            && info.state() == State::Damaged
        {
            let ts = now();
            let mut last = Status::Unavailable;
            for attempt in 0..8 {
                match slots.restore_new(id, backup, info.label(), entropy(attempt), ts) {
                    Ok(new_id) => return Ok(Some(new_id)),
                    Err(Status::Unavailable) => last = Status::Unavailable,
                    Err(e) => return Err(refusal("restore", e)),
                }
            }
            return Err(refusal("restore", last));
        }
        slots.restore(id, backup, now(), &mut String::new()).map(|()| None).map_err(|e| refusal("restore", e))
    }
    /// Copies a verified slot's `save/` directory into `dest_dir/<id>-export-<timestamp>`.
    /// Refuses slots that are `in_use`, `Empty`, or `Damaged`. Returns the created directory path.
    pub fn export_to(&self, id: &str, dest_dir: &Path) -> Result<String, String> {
        let slots = profiles(&self.root)?;
        let info = slots.inspect(id).map_err(|e| refusal("export", e))?;
        if info.in_use() {
            return Err(format!("export: slot {id} is in use by a running game"));
        }
        match info.state() {
            State::Empty => return Err(format!("export: slot {id} is empty")),
            State::Damaged => return Err(format!("export: slot {id} is damaged")),
            State::Provisional | State::Registered => {}
        }
        let (_lock, _durable) = slots.open(id).map_err(|e| refusal("export", e))?;
        let src_save = slots.path(id).map_err(|e| refusal("export", e))?.join("save");
        if !src_save.is_dir() {
            return Err(format!("export: missing save directory for slot {id}"));
        }
        fs::create_dir_all(dest_dir).map_err(|e| format!("export: create {}: {e}", dest_dir.display()))?;
        let target = unique_export_dir(dest_dir, &format!("{id}-export-{}", now()))?;
        if let Err(e) = copy_dir_recursive(&src_save, &target) {
            let _ = fs::remove_dir_all(&target);
            return Err(format!("export: {e}"));
        }
        Ok(super::config::slashes(&target))
    }
    /// Imports a Master save directory (developer session `arcade/cabinet` or exported slot `arcade/master`)
    /// into a new slot using `Profiles::import`. Returns the new slot ID.
    pub fn import_from(&self, source_dir: &Path, label: &str) -> Result<String, String> {
        if !source_dir.is_dir() {
            return Err(format!("import: source directory does not exist: {}", source_dir.display()));
        }
        fs::create_dir_all(&self.root).map_err(|e| format!("import: create {}: {e}", self.root))?;
        let slots = profiles(&self.root)?;
        let label = label.trim();
        let has_cabinet = source_dir.join("arcade/cabinet").is_dir();
        let has_master = source_dir.join("arcade/master").is_dir();
        let staging = if !has_cabinet && has_master {
            let dir = std::env::temp_dir().join(format!("fgo-import-{}-{:x}", std::process::id(), entropy(0)));
            if let Err(e) = retag_master_to_cabinet(source_dir, &dir) {
                let _ = fs::remove_dir_all(&dir);
                return Err(e);
            }
            Some(dir)
        } else {
            None
        };
        let import_path = staging.as_deref().unwrap_or(source_dir);
        let import_str = import_path.to_str().ok_or_else(|| format!("import: bad path \"{}\"", import_path.display()));
        let result = import_str.and_then(|path| {
            let ts = now();
            let attempts = if has_cabinet || has_master { 8 } else { 1 };
            let mut last = Status::Unavailable;
            for attempt in 0..attempts {
                match slots.import(path, label, entropy(attempt), ts) {
                    Ok(new_id) => return Ok(new_id),
                    Err(Status::Unavailable) => last = Status::Unavailable,
                    Err(e) => return Err(refusal("import", e)),
                }
            }
            Err(refusal("import", last))
        });
        if let Some(dir) = staging {
            let _ = fs::remove_dir_all(dir);
        }
        result
    }
}

const SLOT_KEYS: [&CStr; 10] = [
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

struct DirHost(Vec<u8>);
impl Host for DirHost {
    fn read_file(&self, relative: &CStr, capacity: usize) -> fgo_runtime_rs::blob::Result<Vec<u8>> {
        let path = [&self.0, b"/".as_slice(), relative.to_bytes()].concat();
        host::save_read(&path, capacity as u64)
    }
    fn replace_durable(&self, relative: &CStr, data: &[u8]) -> fgo_runtime_rs::blob::Result<()> {
        let path = [&self.0, b"/".as_slice(), relative.to_bytes()].concat();
        host::save_replace(&path, data)
    }
}

/// Verified copy from an exported slot (`"master"` profile tag) into a temporary `"cabinet"` staging directory
/// so `Profiles::import` can validate and import it into a new slot.
fn retag_master_to_cabinet(source_dir: &Path, staging_dir: &Path) -> Result<(), String> {
    fs::create_dir_all(staging_dir).map_err(|e| format!("import: create {}: {e}", staging_dir.display()))?;
    let src_bytes = source_dir.to_str().ok_or_else(|| format!("import: bad path \"{}\"", source_dir.display()))?;
    let dst_bytes = staging_dir.to_str().ok_or_else(|| format!("import: bad path \"{}\"", staging_dir.display()))?;
    let src_root = host::root(src_bytes.as_bytes()).map_err(|e| refusal("import", e))?;
    let dst_root = host::root(dst_bytes.as_bytes()).map_err(|e| refusal("import", e))?;
    let src = Durable::new(Box::new(DirHost(src_root)), b"master", 1, 0).map_err(|e| refusal("import", e))?;
    let dst = Durable::new(Box::new(DirHost(dst_root)), b"cabinet", 1, 0).map_err(|e| refusal("import", e))?;
    for key in SLOT_KEYS {
        let data = match src.read(key, local_growth::BLOB_MAX) {
            Ok(data) => data,
            Err(Status::Unavailable) => continue,
            Err(e) => return Err(refusal("import", e)),
        };
        dst.write(key, &data).map_err(|e| refusal("import", e))?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_play_time_labels() {
        assert_eq!(format_play_time(0), "");
        assert_eq!(format_play_time(1), "< 1m");
        assert_eq!(format_play_time(59), "< 1m");
        assert_eq!(format_play_time(60), "1m");
        assert_eq!(format_play_time(45 * 60), "45m");
        assert_eq!(format_play_time(2 * 3600 + 15 * 60), "2h 15m");
    }
}
