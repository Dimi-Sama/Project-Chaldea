//! The local player number and the virtual card reader that presents it (contract: `src/runtime/local_profile.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get32, seal, unseal},
};
use std::ffi::CStr;

pub const KEY: &CStr = c"profile.local";
const MAGIC: &[u8; 4] = b"FGLP";
const VERSION: u32 = 1;
const CODE_BYTES: usize = 10;
const BLOB_BYTES: usize = 32;

/// `fgo_local_identity`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Identity {
    pub profile_id: u32,
    pub code: [u8; CODE_BYTES],
    pub zero: [u8; 2],
}
impl Identity {
    /// The code is 20 decimal digits, two per byte: twelve zeros and the last eight digits of the number.
    pub fn from_id(profile_id: u32) -> Self {
        let mut code = [0; CODE_BYTES];
        let mut tail = profile_id % 100_000_000;
        for byte in code[6..].iter_mut().rev() {
            let two = (tail % 100) as u8;
            *byte = ((two / 10) << 4) | (two % 10);
            tail /= 100;
        }
        Self { profile_id, code, zero: [0; 2] }
    }
    pub fn valid(&self) -> bool {
        (0x1000_0000..=0x7fff_fffe).contains(&self.profile_id) && self.code == Self::from_id(self.profile_id).code
    }
    fn encode(&self) -> Vec<u8> {
        seal(MAGIC, &[&self.profile_id.to_le_bytes()[..], &self.code, &[0; 6]].concat())
    }
    fn decode(blob: &[u8]) -> Result<Self> {
        let body = unseal(blob, MAGIC).filter(|b| b.len() == 20 && b[14..] == [0; 6]);
        let id = body.map(|b| Self { profile_id: get32(b, 0), code: b[4..14].try_into().unwrap(), zero: [0; 2] });
        id.filter(Self::valid).ok_or(Status::Invalid)
    }
    /// The stored identity, or a new one from `entropy`. A damaged one is never replaced.
    pub fn open(store: &dyn Blobs, entropy: Option<impl FnOnce() -> u64>) -> Result<Self> {
        match store.read(KEY, BLOB_BYTES + 1) {
            Ok(blob) => Self::decode(&blob),
            Err(Status::Unavailable) => {
                let x = entropy.ok_or(Status::Unavailable)?();
                let id = Self::from_id(((x >> 16) % 0x6fff_ffff) as u32 + 0x1000_0000);
                store.write(KEY, &id.encode())?;
                Ok(id)
            }
            Err(e) => Err(e),
        }
    }
}

/// `fgo_local_card`: what a finished read gives the game. Only the local number and its code are ever set.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct CardRecord {
    pub(crate) valid: u8,
    pub(crate) mobile: u8,
    pub(crate) offline_id: [u8; 17],
    pub(crate) access_code: [u8; CODE_BYTES],
    zero: [u8; 3],
    pub(crate) aime_id: u32,
    pub(crate) sega_id_registered: u8,
    zero_end: [u8; 3],
}
impl CardRecord {
    const NONE: Self = Self { valid: 0, mobile: 0, offline_id: [0; 17], access_code: [0; CODE_BYTES], zero: [0; 3], aime_id: u32::MAX, sega_id_registered: 0, zero_end: [0; 3] };
}

/// The original's states that happen here: its confirmation prompt and unit start-up never do.
#[derive(Clone, Copy, PartialEq)]
enum State {
    Idle = 2,
    Polling = 3,
}
/// `fgo_local_reader_stats`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct Stats {
    state: u32,
    sub: u32,
    starts: u64,
    starts_refused: u64,
    presentations: u64,
    cancels: u64,
    updates: u64,
    binds: u64,
}

pub struct Reader {
    /// None: like a reader with no card on it.
    bound: Option<Identity>,
    /// `u64::MAX`: never.
    present_delay_ns: u64,
    state: State,
    /// The last read finished.
    finished: bool,
    start_pending: bool,
    cancel_pending: bool,
    poll_started: u64,
    last_now: u64,
    card: CardRecord,
    stats: Stats,
}
impl Reader {
    pub fn new(bound: Option<Identity>, present_delay_ns: u64) -> Self {
        Self {
            bound,
            present_delay_ns,
            state: State::Idle,
            finished: false,
            start_pending: false,
            cancel_pending: false,
            poll_started: 0,
            last_now: 0,
            card: CardRecord::NONE,
            stats: Stats::default(),
        }
    }
    pub fn update(&mut self, now: u64) {
        if now < self.last_now {
            return;
        }
        self.last_now = now;
        self.stats.updates += 1;
        if std::mem::take(&mut self.start_pending) {
            (self.finished, self.card, self.state, self.poll_started) = (false, CardRecord::NONE, State::Polling, now);
        }
        if std::mem::take(&mut self.cancel_pending) && self.state == State::Polling {
            self.state = State::Idle;
            self.stats.cancels += 1;
        }
        if let (State::Polling, Some(id)) = (self.state, self.bound)
            && self.present_delay_ns != u64::MAX
            && now.wrapping_sub(self.poll_started) >= self.present_delay_ns
        {
            self.card = CardRecord { aime_id: id.profile_id, access_code: id.code, ..CardRecord::NONE };
            (self.state, self.finished) = (State::Idle, true);
            self.stats.presentations += 1;
        }
    }
    pub fn bind(&mut self, id: Option<Identity>, now: u64) {
        self.update(now);
        self.bound = id;
        if id.is_some() {
            if self.state == State::Polling {
                self.poll_started = now;
            }
            self.stats.binds += 1;
        }
    }
    /// Refused while busy, as the original.
    pub fn start(&mut self, now: u64) -> bool {
        self.update(now);
        if self.state != State::Idle {
            self.stats.starts_refused += 1;
            return false;
        }
        self.start_pending = true;
        self.stats.starts += 1;
        self.update(now);
        true
    }
    pub fn cancel(&mut self, now: u64) -> bool {
        self.update(now);
        if self.state != State::Polling {
            return false;
        }
        self.cancel_pending = true;
        self.update(now);
        true
    }
    pub fn is_busy(&self) -> bool {
        self.state != State::Idle
    }
    pub fn card(&self) -> CardRecord {
        self.card
    }
    pub fn is_bound(&self) -> bool {
        self.bound.is_some()
    }
    pub fn stats(&self) -> Stats {
        Stats { state: self.state as u32, sub: self.finished.into(), ..self.stats }
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::blob::ArcadeStorage;
    use std::{
        ffi::{c_int, c_void},
        ptr::null_mut,
    };

    /// `fgo_local_profile_desc`.
    #[repr(C)]
    pub struct Desc {
        pub(crate) interface_version: u32,
        pub(crate) storage: ArcadeStorage,
        pub(crate) entropy: Option<unsafe extern "C" fn(*mut c_void) -> u64>,
        pub(crate) entropy_user: *mut c_void,
    }
    /// `fgo_local_reader_policy`.
    #[repr(C)]
    pub struct CPolicy {
        pub(crate) interface_version: u32,
        pub(crate) present_delay_ns: u64,
    }

    /// # Safety
    /// `d` is null or a valid description, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_profile_open(d: *const Desc, out: *mut *mut Identity) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(null_mut());
            let Some(d) = d.as_ref().filter(|d| d.interface_version == VERSION && d.storage.read.is_some() && d.storage.write.is_some()) else { return Status::Invalid };
            Identity::open(&d.storage, d.entropy.map(|f| move || f(d.entropy_user))).map(|id| out.write(Box::into_raw(Box::new(id)))).into()
        }
    }
    /// # Safety
    /// `p` is null or an open profile, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_profile_identity(p: *const Identity, out: *mut Identity) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { p.as_ref() } {
            Some(id) if !out.is_null() => {
                // SAFETY: the caller's promise.
                unsafe { out.write(*id) };
                Status::Ok
            }
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// `p` is null or an open profile, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_profile_close(p: *mut Identity) -> Status {
        if !p.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(p) });
        }
        Status::Ok
    }
    /// # Safety
    /// `out` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_identity_from_id(id: u32, out: *mut Identity) {
        // SAFETY: the caller's promise.
        unsafe { out.write(Identity::from_id(id)) };
    }
    /// # Safety
    /// `id` is null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_identity_valid(id: *const Identity) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { id.as_ref() }.is_some_and(Identity::valid).into()
    }

    unsafe fn create(id: Option<Identity>, policy: *const CPolicy, out: *mut *mut Reader) -> Status {
        // SAFETY: the promise of the two functions below; `out` was checked there.
        unsafe {
            let Some(policy) = policy.as_ref().filter(|p| p.interface_version == 1) else { return Status::Invalid };
            out.write(Box::into_raw(Box::new(Reader::new(id, policy.present_delay_ns))));
        }
        Status::Ok
    }
    /// # Safety
    /// `id` and `policy` are null or readable, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_create(id: *const Identity, policy: *const CPolicy, out: *mut *mut Reader) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(null_mut());
            match id.as_ref().filter(|id| id.valid()) {
                Some(id) => create(Some(*id), policy, out),
                None => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `policy` is null or readable, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_create_unbound(policy: *const CPolicy, out: *mut *mut Reader) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(null_mut());
            create(None, policy, out)
        }
    }
    /// # Safety
    /// `r` is null or a reader, `id` null or readable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_bind(r: *mut Reader, id: *const Identity, now: u64) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (r.as_mut(), id.as_ref().copied()) } {
            (Some(r), id) if id.is_none_or(|id| id.valid()) => {
                r.bind(id, now);
                Status::Ok
            }
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// `r` is null or a reader.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_bound(r: *const Reader) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { r.as_ref() }.is_some_and(Reader::is_bound).into()
    }
    /// # Safety
    /// `r` is null or a reader, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_destroy(r: *mut Reader) -> Status {
        if !r.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(r) });
        }
        Status::Ok
    }
    /// # Safety
    /// `r` is null or a reader.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_update(r: *mut Reader, now: u64) {
        // SAFETY: the caller's promise.
        if let Some(r) = unsafe { r.as_mut() } {
            r.update(now);
        }
    }

    /// The unit's questions: each brings the reader to `now` first.
    macro_rules! questions {
        ($($name:ident($r:ident) $answer:expr;)*) => {$(
            /// # Safety
            /// `r` is null or a reader.
            #[unsafe(no_mangle)]
            pub unsafe extern "C" fn $name(r: *mut Reader, now: u64) -> u32 {
                // SAFETY: the caller's promise.
                let Some($r) = (unsafe { r.as_mut() }) else { return 0 };
                $r.update(now);
                u32::from($answer)
            }
        )*};
    }
    questions! {
        fgo_local_reader_active(_r) true;
        fgo_local_reader_ready(_r) true;
        fgo_local_reader_connected(_r) true;
        fgo_local_reader_busy(r) r.is_busy();
        fgo_local_reader_has_error(_r) false;
        fgo_local_reader_error(_r) false;
        fgo_local_reader_error_detail(_r) false;
        fgo_local_reader_confirm_pending(_r) false;
        fgo_local_reader_confirm_kind(_r) false;
    }
    /// # Safety
    /// `r` is null or a reader.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_confirm_answer(r: *mut Reader, _accept: u32, now: u64) -> u32 {
        // SAFETY: the caller's promise. There is never a prompt to answer.
        unsafe { fgo_local_reader_confirm_pending(r, now) }
    }
    /// # Safety
    /// `r` is null or a reader.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_start(r: *mut Reader, _flag: u32, now: u64) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { r.as_mut() }.is_some_and(|r| r.start(now)).into()
    }
    /// # Safety
    /// `r` is null or a reader.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_cancel(r: *mut Reader, now: u64) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { r.as_mut() }.is_some_and(|r| r.cancel(now)).into()
    }
    /// # Safety
    /// `r` is null or a reader, `out` writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_card(r: *mut Reader, now: u64, out: *mut CardRecord) {
        // SAFETY: the caller's promise.
        unsafe {
            fgo_local_reader_update(r, now);
            out.write(r.as_ref().map_or(CardRecord::NONE, |r| r.card));
        }
    }
    /// # Safety
    /// `r` is null or a reader, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_reader_stats_get(r: *const Reader, out: *mut Stats) {
        // SAFETY: the caller's promise.
        unsafe {
            if let Some(r) = r.as_ref().filter(|_| !out.is_null()) {
                out.write(r.stats());
            }
        }
    }
}
