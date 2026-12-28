//! The cabinet service as the game's service library sees it (contract: `src/guest/boot/arcade_blocks.h`): the block of
//! requests it writes, the block of state it reads, and the game's own settings file for the time before both.
//!
//! Only what was read in the library's own code is written. A request whose layout is not known is reported and stays without
//! an answer, as if the service had not come to it yet; one to a protected part of the service never gets one.
use crate::{
    Status,
    arcade_service::{BACKUP, CREDIT, Class, ERROR, LanRole, Machine, PROCESS, SEQUENCE, SUBSYSTEMS},
    blob::Result,
};

pub const REQUEST_BYTES: usize = 0x1870;
pub const STATE_BYTES: usize = 0x1b808;
type Requests = [u8; REQUEST_BYTES];
type State = [u8; STATE_BYTES];

/// A part of both blocks: the arguments of the controllers in the library's constructor (0x1041cc0).
struct Section {
    subsystem: u32,
    request: usize,
    state: usize,
    /// The bytes after the request's two numbers, where the library's code was read.
    info: Option<usize>,
}
const fn section(subsystem: u32, request: usize, state: usize) -> Section {
    Section { subsystem, request, state, info: None }
}
const fn known(subsystem: u32, request: usize, state: usize, info: usize) -> Section {
    Section { subsystem, request, state, info: Some(info) }
}
const SECTIONS: [Section; 17] = [
    known(BACKUP, 0x0, 0x268, 0x210),
    section(6, 0x218, 0x370),
    section(14, 0xb78, 0xb48),
    section(SEQUENCE, 0xbb8, SEQUENCE_STATE),
    section(9, 0xbf0, 0x1968),
    section(CREDIT, 0xc40, CREDIT_STATE),
    section(12, 0xc84, 0x3200),
    section(13, 0xcc0, 0x4a10),
    section(10, 0xd00, 0x0),
    section(11, 0xe10, 0x52c8),
    section(5, 0x161c, 0x5d1c),
    section(15, 0x1628, 0x5468),
    section(4, 0x1808, NETWORK_STATE),
    section(3, 0x1810, 0x5d14),
    known(PROCESS, 0x1818, PROCESS_STATE, 0x20),
    known(ERROR, 0x1848, 0x6ad0, 4),
    section(16, 0x1854, 0xa440),
];
const SEQUENCE_STATE: usize = 0x58;
const CREDIT_STATE: usize = 0x3120;
const PROCESS_STATE: usize = 0x4e50;
const NETWORK_STATE: usize = 0x4e68;
const BACKUP_ALIVE: usize = 0x268 + 0x19a;
/// The LAN installation: 0x1041780, 0x105e370.
const LAN_INSTALL: usize = 0x6108;
const PLAYER_COUNT: usize = 0xa44c;
const LANGUAGE: usize = 0xa450;
const SYSTEM: usize = 0xa470;
/// `ERROR`'s task that says one; its number and sub-number are shown.
const ERROR_SET: u32 = 1;

fn number(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().expect("four bytes"))
}
fn put<const N: usize>(b: &mut [u8], at: usize, bytes: [u8; N]) {
    b[at..at + N].copy_from_slice(&bytes);
}
/// Our ASCII in the block's UTF-16: `chars` of them with the zeros, one at least.
fn put_wide(b: &mut [u8], at: usize, chars: usize, text: &[u8]) {
    let mut left = text.iter().take(chars - 1).take_while(|c| **c != 0);
    for unit in b[at..at + 2 * chars].as_chunks_mut().0 {
        *unit = u16::from(left.next().copied().unwrap_or(0)).to_le_bytes();
    }
}

/// What does not wait for a request: the service's life, and what the cabinet is set up with. The board's and the key's
/// identity, the region and the model stay the zeros of "none": nothing here has them.
fn publish(m: &Machine, s: &mut State) {
    s[PROCESS_STATE + 8] = (m.ready != 0).into();
    put(s, PROCESS_STATE + 0x10, m.boot_clock.to_le_bytes());
    put(s, PLAYER_COUNT, m.player_count.to_le_bytes());
    s[BACKUP_ALIVE] = (m.backup_alive != 0).into();
    put_wide(s, LANGUAGE, 16, &m.language);
    put_wide(s, SYSTEM + 0x7c, 5, &m.game_id);
    for (i, size) in m.display.iter().enumerate() {
        let [width, height] = if (i as u32) < m.display_count { *size } else { [0; 2] };
        put(s, SYSTEM + 0x88 + 8 * i, width.to_le_bytes());
        put(s, SYSTEM + 0x8c + 8 * i, height.to_le_bytes());
    }
    /* CreditCtrl's settings (0x1077a50, 0x1052320, 0x240ee0): free play, and the coins for a credit */
    let credit = &m.credit_configuration;
    if credit.version != 0 {
        s[CREDIT_STATE + 0x46] = credit.free_play as u8;
        put(s, CREDIT_STATE + 0x54, credit.coin_to_credit.to_le_bytes());
    }
    /* the local credit unit is "there" (0x1052670, 0x1052420). The player's credits stay 0: nobody gives a coin */
    if m.credit_unit != 0 {
        s[CREDIT_STATE] = 1;
        if credit.game_cost != 0 {
            put(s, CREDIT_STATE + 0x58, credit.game_cost.to_le_bytes());
        }
    }
    /* before its start parameters the service has no role: neither flag, which means "not known yet" */
    let lan = &m.lan_install;
    if lan.configured != 0 {
        s[LAN_INSTALL] = (lan.role == LanRole::CLIENT).into();
        s[LAN_INSTALL + 1] = (lan.role == LanRole::SERVER).into();
        s[LAN_INSTALL + 2] = (lan.exit_needed != 0).into();
        put(s, LAN_INSTALL + 4, lan.server_count.to_le_bytes());
    }
    /* the cabinet's LAN interface, if the set-up has one (0x1086010, 0x1085f00). The two flags after `there` say that a
    place or the Internet is reached: never */
    let net = &m.network;
    let there = net.lan_available != 0;
    s[NETWORK_STATE + 0xc] = there.into();
    s[NETWORK_STATE + 0xd] = (there && net.lan_dhcp != 0).into();
    let addresses = [net.lan_address, net.lan_mask, net.lan_gateway, net.lan_primary_dns, net.lan_secondary_dns];
    for (i, address) in addresses.into_iter().enumerate() {
        put(s, NETWORK_STATE + 0x10 + 4 * i, if there { address } else { [0; 4] });
    }
    s[NETWORK_STATE + 0x458] = there.into();
}

/// `fgo_arcade_binding_stats`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Stats {
    exchanges: u64,
    requests_served: u64,
    requests_unserved: u64,
    requests_protected: u64,
    unverified_changes: u64,
    first_unserved_set: u32,
    first_unserved_subsystem: u32,
    first_unserved_task: u32,
    zero: u32,
    first_unserved_exchange: u64,
}
/// What an exchange asks of its service and its owner.
trait Host {
    /// Or the status, as the service gave it.
    fn machine(&self) -> std::result::Result<Machine, u32>;
    /// Whether it succeeded.
    fn request(&self, subsystem: u32, task: u32, info: &[u8]) -> std::result::Result<bool, u32>;
    fn note(&self, text: &str);
}
struct Ledger {
    seen: Box<Requests>,
    /// The number after that of the task of each section that was already reported.
    reported: [u32; SECTIONS.len()],
    stats: Stats,
}
impl Ledger {
    fn new() -> Self {
        Self { seen: Box::new([0; REQUEST_BYTES]), reported: [0; SECTIONS.len()], stats: Stats::default() }
    }
    /// What to say about a request that gets no answer, once for each.
    fn unserved(&mut self, index: usize, [task_number, task]: [u32; 2], protected: bool, bytes: &[u8]) -> Option<String> {
        let mark = task_number.wrapping_add(1);
        if self.reported[index] == mark {
            return None;
        }
        self.reported[index] = mark;
        let (subsystem, s) = (SECTIONS[index].subsystem, &mut self.stats);
        *if protected { &mut s.requests_protected } else { &mut s.requests_unserved } += 1;
        if s.first_unserved_set == 0 && !protected {
            (s.first_unserved_set, s.first_unserved_subsystem) = (1, subsystem);
            (s.first_unserved_task, s.first_unserved_exchange) = (task, s.exchanges);
        }
        let (kind, exchange) = (if protected { "protected" } else { "unserved" }, s.exchanges);
        let bytes: String = bytes.iter().take(48).map(|b| format!("{b:02x}")).collect();
        let name = name(subsystem);
        Some(format!("{kind} request left unacknowledged: subsystem {name}, task number {task_number}, task {task}, exchange {exchange}, bytes {bytes}"))
    }
}
fn name(subsystem: u32) -> &'static str {
    SUBSYSTEMS[subsystem as usize].0.to_str().unwrap_or("?")
}
const INVALID: u32 = Status::Invalid as u32;
const UNAVAILABLE: u32 = Status::Unavailable as u32;

/// One turn of the service library. The owner may look at the numbers from inside `note`: nothing is borrowed then.
fn exchange(ledger: &std::cell::RefCell<Ledger>, host: &impl Host, requests: &Requests, state: &mut State) -> std::result::Result<(), u32> {
    let machine = host.machine()?;
    if !machine.credit_configuration.valid() {
        return Err(INVALID);
    }
    publish(&machine, state);
    let say = |text: Option<String>| text.iter().for_each(|t| host.note(t));
    for (index, section) in SECTIONS.iter().enumerate() {
        let from = section.request;
        let part = &requests[from..SECTIONS.get(index + 1).map_or(REQUEST_BYTES, |s| s.request)];
        let protected = matches!(SUBSYSTEMS[section.subsystem as usize].1, Class::Protected);
        /* the two that are answered only with the local play: SequenceCtrl::beginPlay and endPlay, and CreditCtrl::payGameCost
        (0x1051be0, 0x1053380, 0x10527d0), whose answer is 4 bytes further */
        let (info, answer) = match (section.info, section.subsystem) {
            (Some(info), _) => (info, section.state),
            (_, SEQUENCE) if machine.play_session != 0 => (0x30, section.state),
            (_, CREDIT) if machine.credit_unit != 0 => (0x38, section.state + 4),
            _ => {
                let mut l = ledger.borrow_mut();
                if part != &l.seen[from..from + part.len()] {
                    l.stats.unverified_changes += 1;
                    l.reported[index] = 0;
                    let text = l.unserved(index, [number(part, 0), number(part, 4)], protected, part);
                    drop(l);
                    say(text);
                }
                continue;
            }
        };
        let [asked, task] = [number(part, 0), number(part, 4)];
        if asked <= number(state, answer) {
            continue; /* the library itself compares like this */
        }
        let request = &requests[from..from + 8 + info];
        match if protected { Err(UNAVAILABLE) } else { host.request(section.subsystem, task, &request[8..]) } {
            Ok(succeeded) => {
                /* an error's number and sub-number (0x1077c10, 0x1092fe0) are there before the answer is */
                if succeeded && section.subsystem == ERROR && task == ERROR_SET {
                    state[section.state + 8..section.state + 12].copy_from_slice(&request[8..12]);
                }
                state[answer + 4] = succeeded.into();
                put(state, answer, asked.to_le_bytes());
                let exchange = {
                    let s = &mut ledger.borrow_mut().stats;
                    s.requests_served += 1;
                    s.exchanges
                };
                let (name, succeeded) = (name(section.subsystem), u32::from(succeeded));
                host.note(&format!("request served: subsystem {name}, task number {asked}, task {task}, succeeded {succeeded}, exchange {exchange}"));
            }
            Err(UNAVAILABLE) => {
                let text = ledger.borrow_mut().unserved(index, [asked, task], protected, request);
                say(text);
            }
            Err(e) => return Err(e),
        }
    }
    /* who plays, with what this very exchange changed. The accounting's handle and the Aime card's number stay 0 */
    if machine.play_session != 0 {
        let machine = host.machine().map_err(|_| INVALID)?;
        for (i, playing) in machine.playing.iter().enumerate().take(machine.player_count as usize) {
            state[SEQUENCE_STATE + 0x1b0 + 0xc * i] = (*playing != 0).into();
        }
    }
    let mut l = ledger.borrow_mut();
    *l.seen = *requests;
    l.stats.exchanges += 1;
    Ok(())
}

/* ---- "ram/PreData.bin", the game's settings before it starts its cabinet service */
pub const PREDATA_BYTES: usize = 0x90;
const PREDATA_HEADER: usize = 0x10;
const PREDATA_MAGIC: u32 = 0x1711_1116;
const PREDATA_DATA: u32 = 0x80;
/// In the data: the start-up mode, the only choice here.
const STARTUP_MODE: usize = 0x43;
const MAIN_UNIT: u32 = 1;
fn crc16(bytes: &[u8]) -> [u8; 2] {
    let bit = |c: u16| if c & 0x8000 != 0 { c << 1 ^ 0x1021 } else { c << 1 };
    bytes.iter().fold(0xffff, |c: u16, b| (0..8).fold(c ^ u16::from(*b) << 8, |c, _| bit(c))).to_le_bytes()
}
fn predata_encode(startup_mode: u32) -> Result<[u8; PREDATA_BYTES]> {
    if startup_mode > MAIN_UNIT {
        return Err(Status::Invalid);
    }
    let mut out = [0; PREDATA_BYTES];
    let (header, data) = out.split_at_mut(PREDATA_HEADER);
    put(data, 0, PREDATA_MAGIC.to_le_bytes());
    put(data, 4, PREDATA_DATA.to_le_bytes());
    put(data, 0x45, [1; 3]); /* the game's own defaults: 0x2524c0 */
    data[STARTUP_MODE] = startup_mode as u8;
    put(header, 0, PREDATA_DATA.to_le_bytes());
    put(header, 4, crc16(data));
    put(header, 14, crc16(&header[..14]));
    Ok(out)
}
/// The start-up mode of a file that the game would accept.
fn predata_decode(file: &[u8]) -> Result<u32> {
    if file.len() != PREDATA_BYTES {
        return Err(Status::Invalid);
    }
    let (header, data) = file.split_at(PREDATA_HEADER);
    let numbers = number(header, 0) == PREDATA_DATA && number(data, 0) == PREDATA_MAGIC && number(data, 4) == PREDATA_DATA;
    let sums = crc16(&header[..14]) == header[14..] && crc16(data) == header[4..6];
    if numbers && sums { Ok(u32::from(data[STARTUP_MODE] != 0)) } else { Err(Status::Invalid) }
}

mod ffi {
    use super::*;
    use crate::arcade_service::ffi::{Reply, Request, Service, fgo_arcade_service_machine, fgo_arcade_service_request};
    use std::{
        cell::RefCell,
        ffi::{CString, c_char, c_void},
        mem::MaybeUninit,
        slice,
    };

    type Note = unsafe extern "C" fn(user: *mut c_void, text: *const c_char);
    /// `fgo_arcade_binding`
    pub struct Binding {
        service: *mut Service,
        note: Option<Note>,
        note_user: *mut c_void,
        ledger: RefCell<Ledger>,
    }
    impl Host for Binding {
        fn machine(&self) -> std::result::Result<Machine, u32> {
            let mut m = MaybeUninit::<Machine>::zeroed();
            // SAFETY: the service outlives its binding; every bit pattern is a machine, the zeros too.
            unsafe {
                match fgo_arcade_service_machine(self.service, m.as_mut_ptr()) {
                    0 => Ok(m.assume_init()),
                    e => Err(e),
                }
            }
        }
        fn request(&self, subsystem: u32, task: u32, info: &[u8]) -> std::result::Result<bool, u32> {
            let request = Request { subsystem, task, info: info.as_ptr(), info_bytes: info.len() as u32 };
            let mut reply = Reply { succeeded: 0 };
            // SAFETY: as above.
            match unsafe { fgo_arcade_service_request(self.service, &request, &mut reply) } {
                0 => Ok(reply.succeeded != 0),
                e => Err(e),
            }
        }
        fn note(&self, text: &str) {
            if let (Some(note), Ok(text)) = (self.note, CString::new(text)) {
                // SAFETY: the owner's function, with what it was given for.
                unsafe { note(self.note_user, text.as_ptr()) }
            }
        }
    }

    /// # Safety
    /// Every function here: pointers are null or valid for what they are, and a binding is null or from here and not yet
    /// destroyed. The service, and `note` with its user, are there for as long as the binding.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_binding_create(service: *mut Service, note: Option<Note>, note_user: *mut c_void, out: *mut *mut Binding) -> Status {
        if service.is_null() || out.is_null() {
            return Status::Invalid;
        }
        let binding = Binding { service, note, note_user, ledger: RefCell::new(Ledger::new()) };
        // SAFETY: the caller's promise.
        unsafe { out.write(Box::into_raw(Box::new(binding))) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_arcade_binding_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_binding_destroy(b: *mut Binding) -> Status {
        if b.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        drop(unsafe { Box::from_raw(b) });
        Status::Ok
    }
    /// # Safety
    /// See `fgo_arcade_binding_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_binding_stats_get(b: *const Binding, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        let (Some(b), false) = (unsafe { b.as_ref() }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        unsafe { out.write(b.ledger.borrow().stats) }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_arcade_binding_create`; the two blocks are whole and the caller's until the call is over.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_binding_exchange(b: *const Binding, requests: *const Requests, state: *mut State) -> u32 {
        // SAFETY: the caller's promise.
        let (Some(b), Some(requests), Some(state)) = (unsafe { (b.as_ref(), requests.as_ref(), state.as_mut()) }) else { return INVALID };
        exchange(&b.ledger, b, requests, state).err().unwrap_or(Status::Ok as u32)
    }
    /// # Safety
    /// See `fgo_arcade_binding_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_predata_encode(startup_mode: *const u32, out: *mut [u8; PREDATA_BYTES]) -> Status {
        // SAFETY: the caller's promise.
        let (Some(mode), false) = (unsafe { startup_mode.as_ref() }, out.is_null()) else { return Status::Invalid };
        // SAFETY: the caller's promise.
        predata_encode(*mode).map(|file| unsafe { out.write(file) }).into()
    }
    /// # Safety
    /// See `fgo_arcade_binding_create`; `file` has `bytes` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_arcade_predata_decode(file: *const u8, bytes: u64, startup_mode: *mut u32) -> Status {
        if file.is_null() || startup_mode.is_null() || bytes != PREDATA_BYTES as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        predata_decode(unsafe { slice::from_raw_parts(file, PREDATA_BYTES) }).map(|mode| unsafe { startup_mode.write(mode) }).into()
    }
}
