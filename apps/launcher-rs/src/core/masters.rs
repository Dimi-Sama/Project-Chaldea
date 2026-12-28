//! Master slots, through the runtime's own store (`src/runtime-rs/src/profile_store.rs`): the save format, its verification
//! and its locks stay in one tested place.
use fgo_runtime_rs::{
    Status,
    profile_store::{Info, Profiles},
};
use std::{
    path::Path,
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
            in_use: i.in_use(),
            problem: i.problem().into(),
        }
    }
}

/// The slots of a directory given by the user, which may be relative.
pub fn profiles(root: &str) -> Result<Profiles, String> {
    let absolute = std::path::absolute(root).ok().and_then(|p| p.into_os_string().into_string().ok());
    absolute.and_then(|p| Profiles::at(&p).ok()).ok_or_else(|| format!("bad profiles root \"{root}\""))
}
pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs()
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
    /// The current save is backed up first.
    pub fn restore(&self, id: &str, backup: &str) -> Result<(), String> {
        let slots = profiles(&self.root)?;
        busy(&slots, "restore", id).map_or(Ok(()), Err)?;
        slots.restore(id, backup, now(), &mut String::new()).map_err(|e| refusal("restore", e))
    }
}
