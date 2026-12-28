//! The Master slot as a session of the running game: bound when the player chooses one in the menu, released when the game
//! ends that player's session (contract and order of the steps: `src/runtime/frontend/master_session.h`).
use crate::{
    Status,
    arcade_storage::Durable,
    blob::Result,
    local_profile::{Identity, Reader},
    profile_store::{BACKUP_BYTES, ID_BYTES, Info, Lock, PATH_BYTES, Profiles, State},
};
use std::cell::Cell;

/// `fgo_master_session_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(crate) struct Stats {
    binds: u64,
    unbinds: u64,
    bind_failures: u64,
    storage_reads: u64,
    storage_writes: u64,
    unbound_refusals: u64,
}
/// The slot in play. The store is closed before the lock is released.
struct Bound {
    store: Box<Durable>,
    _lock: Lock,
    since_ns: u64,
    since_unix: u64,
}
pub struct Session {
    profiles: Profiles,
    entropy: ffi::Entropy,
    bound: Option<Bound>,
    /// Of the bound slot, with a NUL.
    id: [u8; ID_BYTES],
    stats: Cell<Stats>,
}
impl Session {
    fn count(&self, what: fn(&mut Stats) -> &mut u64) {
        let mut stats = self.stats.get();
        *what(&mut stats) += 1;
        self.stats.set(stats);
    }
    /// The store the game reads and writes: the bound slot's, or none.
    fn store(&self, what: fn(&mut Stats) -> &mut u64) -> Result<&Durable> {
        self.count(if self.bound.is_some() { what } else { |s| &mut s.unbound_refusals });
        self.bound.as_ref().map(|b| &*b.store).ok_or(Status::Unavailable)
    }
    /// The slot as it was found, its player number, and the backup made of it (also when the bind then fails).
    fn bind(&mut self, reader: &mut Reader, id: &str, now_ns: u64, now_unix: u64, backup: &mut String) -> Result<(Info, Identity)> {
        let info = self.profiles.inspect(id)?;
        if info.in_use() {
            return Err(Status::Unavailable);
        }
        match info.state() {
            State::Damaged => return Err(Status::Invalid),
            State::Empty => {}
            /* before this session's own lock: a backup takes it too */
            _ => *backup = self.profiles.backup(id, "session", now_unix, true)?.unwrap_or_default(),
        }
        let (lock, store) = self.profiles.open(id)?;
        let store = Box::new(store);
        let who = Identity::open(&*store, Some(|| self.entropy.draw()))?;
        reader.bind(Some(who), now_ns);
        /* the launcher's own notes: a failure does not stop the session */
        let _ = self.profiles.note_session(id, now_unix, 0);
        crate::blob::put_text(&mut self.id, id.as_bytes());
        self.bound = Some(Bound { store, _lock: lock, since_ns: now_ns, since_unix: now_unix });
        Ok((info, who))
    }
    fn unbind(&mut self, reader: &mut Reader, now_ns: u64) {
        let Some(Bound { store, _lock: lock, since_ns, since_unix }) = self.bound.take() else { return };
        reader.bind(None, now_ns);
        drop(store);
        drop(lock);
        let id = std::mem::replace(&mut self.id, [0; ID_BYTES]);
        let id = id.split(|&c| c == 0).next().and_then(|id| str::from_utf8(id).ok()).unwrap_or_default();
        if now_ns > since_ns {
            let _ = self.profiles.note_session(id, since_unix, (now_ns - since_ns) / 1_000_000_000);
        }
        self.count(|s| &mut s.unbinds);
    }
    fn create_slot(&self, now_unix: u64) -> Result<String> {
        /* Unavailable: a slot of that id exists, another number is drawn */
        let mut tries = (0..8).map(|_| self.profiles.create("", self.entropy.draw(), now_unix));
        tries.find(|r| !matches!(r, Err(Status::Unavailable))).unwrap_or(Err(Status::Unavailable))
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::{
        arcade_storage::ffi::interface,
        blob::{ArcadeStorage, put_text},
        host,
    };
    use std::{
        ffi::{CStr, c_char, c_void},
        ptr::null_mut,
    };

    pub struct Entropy {
        draw: unsafe extern "C" fn(*mut c_void) -> u64,
        user: *mut c_void,
    }
    impl Entropy {
        pub fn draw(&self) -> u64 {
            // SAFETY: the owner's function with its own pointer (fgo_master_session_create).
            unsafe { (self.draw)(self.user) }
        }
    }
    /// The session with the card reader it was given, which other callers share under the owner's lock.
    pub struct Shared {
        session: Session,
        reader: *mut Reader,
    }
    /// `fgo_master_session_desc`.
    #[repr(C)]
    pub struct Desc {
        pub(crate) interface_version: u32,
        pub(crate) profiles_root: *const c_char,
        pub(crate) reader: *mut Reader,
        pub(crate) entropy: Option<unsafe extern "C" fn(*mut c_void) -> u64>,
        pub(crate) entropy_user: *mut c_void,
    }
    /// `fgo_master_binding`.
    #[repr(C)]
    pub struct Binding {
        pub id: [u8; ID_BYTES],
        pub profile_id: u32,
        pub backup: [u8; BACKUP_BYTES],
        pub zero: u32,
        pub info: Info,
    }
    impl Binding {
        pub fn none() -> Self {
            // SAFETY: plain data, for which zeros are valid (the state 0 is `Empty`).
            unsafe { std::mem::zeroed() }
        }
    }

    unsafe extern "C" fn read(user: *mut c_void, key: *const c_char, out: *mut c_void, capacity: u64, bytes: *mut u64) -> u32 {
        // SAFETY: `user` is the session of fgo_master_session_create; the rest is passed on to the slot's own store.
        unsafe {
            match (*user.cast::<Shared>()).session.store(|s| &mut s.storage_reads).map(interface) {
                Ok(ArcadeStorage { user, read: Some(read), .. }) => read(user, key, out, capacity, bytes),
                _ => Status::Unavailable as u32,
            }
        }
    }
    unsafe extern "C" fn write(user: *mut c_void, key: *const c_char, data: *const c_void, bytes: u64) -> u32 {
        // SAFETY: as read.
        unsafe {
            match (*user.cast::<Shared>()).session.store(|s| &mut s.storage_writes).map(interface) {
                Ok(ArcadeStorage { user, write: Some(write), .. }) => write(user, key, data, bytes),
                _ => Status::Unavailable as u32,
            }
        }
    }

    /// # Safety
    /// Every function here: a session is null or from this function and used by one thread at a time; its reader outlives
    /// it; other pointers are null or valid for what the header says.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_create(d: *const Desc, out: *mut *mut Shared, storage: *mut ArcadeStorage) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if out.is_null() {
                return Status::Invalid;
            }
            out.write(null_mut());
            let Some(d) = d.as_ref().filter(|d| d.interface_version == 1 && !d.profiles_root.is_null() && !storage.is_null()) else { return Status::Invalid };
            let (Some(reader), Some(draw)) = (d.reader.as_ref(), d.entropy) else { return Status::Invalid };
            let root = host::root(CStr::from_ptr(d.profiles_root).to_bytes()).ok().and_then(|r| String::from_utf8(r).ok());
            /* the reader starts without a profile */
            let Some(root) = root.filter(|r| r.len() < PATH_BYTES && !reader.is_bound()) else { return Status::Invalid };
            let Ok(profiles) = Profiles::at(&root) else { return Status::Invalid };
            let session = Session { profiles, entropy: Entropy { draw, user: d.entropy_user }, bound: None, id: [0; ID_BYTES], stats: Cell::default() };
            let shared = Box::into_raw(Box::new(Shared { session, reader: d.reader }));
            storage.write(ArcadeStorage { user: shared.cast(), read: Some(read), write: Some(write) });
            out.write(shared);
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_master_session_create`; the session and its storage are not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_destroy(s: *mut Shared) {
        if !s.is_null() {
            // SAFETY: the caller's promise.
            unsafe {
                fgo_master_session_unbind(s, 0);
                drop(Box::from_raw(s));
            }
        }
    }
    /// # Safety
    /// See `fgo_master_session_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_bind(s: *mut Shared, id: *const c_char, now_ns: u64, now_unix: u64, out: *mut Binding) -> Status {
        // SAFETY: the caller's promise; the binding is plain data, for which zeros are valid, and it is cleared first so that
        // its padding stays zero.
        unsafe {
            let Some(s) = s.as_mut().filter(|s| s.session.bound.is_none() && !out.is_null() && !id.is_null()) else { return Status::Invalid };
            let Some(id) = CStr::from_ptr(id).to_str().ok().filter(|id| s.session.profiles.names(id)) else { return Status::Invalid };
            out.write_bytes(0, 1);
            let mut backup = String::new();
            let result = s.session.bind(&mut *s.reader, id, now_ns, now_unix, &mut backup);
            put_text(&mut (*out).backup, backup.as_bytes());
            s.session.count(if result.is_ok() { |s| &mut s.binds } else { |s| &mut s.bind_failures });
            result
                .map(|(info, who)| {
                    ((*out).id, (*out).profile_id) = (s.session.id, who.profile_id);
                    (*out).info = info;
                })
                .into()
        }
    }
    /// # Safety
    /// See `fgo_master_session_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_unbind(s: *mut Shared, now_ns: u64) -> Status {
        // SAFETY: the caller's promise.
        let Some(s) = (unsafe { s.as_mut() }) else { return Status::Invalid };
        // SAFETY: the reader outlives the session.
        s.session.unbind(unsafe { &mut *s.reader }, now_ns);
        Status::Ok
    }
    /// # Safety
    /// See `fgo_master_session_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_bound(s: *const Shared) -> *const c_char {
        // SAFETY: the caller's promise.
        unsafe { s.as_ref() }.map_or(c"".as_ptr(), |s| s.session.id.as_ptr().cast())
    }
    /// # Safety
    /// See `fgo_master_session_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_root(s: *const Shared) -> *const c_char {
        // SAFETY: the caller's promise.
        unsafe { s.as_ref() }.map_or(c"", |s| s.session.profiles.root()).as_ptr()
    }
    /// # Safety
    /// See `fgo_master_session_create`; `id_out` holds an id.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_create_slot(s: *mut Shared, now_unix: u64, id_out: *mut [u8; ID_BYTES]) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(s), Some(out)) = (s.as_ref(), id_out.as_mut()) else { return Status::Invalid };
            let made = s.session.create_slot(now_unix);
            put_text(out, made.as_deref().unwrap_or_default().as_bytes());
            made.map(drop).into()
        }
    }
    /// # Safety
    /// See `fgo_master_session_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_master_session_stats_get(s: *const Shared, out: *mut Stats) {
        // SAFETY: the caller's promise.
        if let (Some(s), false) = (unsafe { s.as_ref() }, out.is_null()) {
            // SAFETY: the same.
            unsafe { out.write(s.session.stats.get()) };
        }
    }
}
