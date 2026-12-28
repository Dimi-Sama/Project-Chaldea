//! The buffers that the game makes on the graphics device, and its commands on them (contract:
//! `src/guest/boot/executor/guest_buffers.h`).
use super::eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX};
use std::{
    collections::BTreeMap,
    ffi::{CStr, CString, c_char, c_void},
    fmt::{Arguments, Write},
    ptr,
};

/// `fgo_buffers_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    create: unsafe extern "C" fn(u64, u32, *mut u32) -> u32,
    release: unsafe extern "C" fn(u32) -> u32,
    map: unsafe extern "C" fn(u32, u64, u64, *mut *mut c_void) -> u32,
    unmap: unsafe extern "C" fn(u32) -> u32,
    write: unsafe extern "C" fn(u32, u64, *const c_void, u64) -> u32,
    flush: unsafe extern "C" fn(u32, u64, u64) -> u32,
    copy: unsafe extern "C" fn(u32, u64, u32, u64, u64) -> u32,
    address: unsafe extern "C" fn(u32, *mut [u64; 3]) -> u32,
    resident: unsafe extern "C" fn(u32, u32) -> u32,
    command: unsafe extern "C" fn(*const c_char, *const [u64; 5]) -> u32,
    log: unsafe extern "C" fn(*const c_char),
    pass: unsafe extern "C" fn() -> u32,
    refused: unsafe extern "C" fn(),
    in_order: u32,
    device_memory: u32,
}
/// `fgo_buffers_counts`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Counts {
    created: u32,
    address_queries: u32,
    first_address_query: u32,
    resident: u32,
    entries: u32,
}
/// `fgo_buffers_stop`
#[repr(C)]
pub struct CStop {
    symbol: [u8; 40],
    reason: [u8; 96],
    detail: u64,
}

/// Why the run cannot go on: the place, if it has a name of its own, and what happened there.
struct Stop {
    symbol: &'static str,
    reason: &'static str,
    detail: u64,
}
fn stop<T>(symbol: &'static str, reason: &'static str, detail: impl Into<u64>) -> Result<T, Stop> {
    Err(Stop { symbol, reason, detail: detail.into() })
}
/// What a function of the device said: 0 is done.
fn done(status: u32, symbol: &'static str, reason: &'static str, detail: u32) -> Result<(), Stop> {
    if status == 0 { Ok(()) } else { stop(symbol, reason, detail) }
}

/// FGO_BUFFERS_*
#[repr(u32)]
enum Outcome {
    Pass = 0,
    Too = 1,
    Done = 2,
    Bridged = 3,
}
const STOPPED: u32 = 4;
const UNAVAILABLE: u32 = crate::Status::Unavailable as u32;

/// A buffer of the device; or only a name, for one that the game made without any bytes.
#[derive(Clone, Copy, Default)]
struct Buffer {
    only_a_name: bool,
    bytes: u64,
    /// What part of it the game has in its memory: its first byte, and how many.
    mapped: Option<(u64, u64)>,
    access: u32,
}
/// The names of those are from here on, where the device has none.
const NAMES: u32 = 0x4000_0000;
/// In whose name the game's own function that makes a buffer stops.
const MAKE: u32 = 0xc0_9df0;
/// How much is given to the device at once.
const PIECE: u64 = 65536;

fn within(offset: u64, bytes: u64, whole: u64) -> bool {
    offset.checked_add(bytes).is_some_and(|end| end <= whole)
}
fn in_image(address: u64) -> u64 {
    const IMAGE: u64 = 0x1_4000_0000;
    if (IMAGE..IMAGE + 0x203_9000).contains(&address) { address - IMAGE } else { address }
}
fn leave(m: Machine) {
    m.set_stack(m.stack() + 8);
}

/// `fgo_buffers`
pub struct Buffers {
    host: Host,
    all: BTreeMap<u32, Buffer>,
    /// Where the last buffer was bound, and which; 0: none.
    bound: (u32, u32),
    names: u32,
    offsets_noted: u32,
    placement_noted: bool,
    counts: Counts,
    /// By the game's storage flags, without and with data: how many, and their bytes.
    asked: [[(u64, u64); 2]; 16],
}
macro_rules! say {
    ($to:expr, $($text:tt)*) => { $to.log(format_args!($($text)*)) };
}

impl Buffers {
    fn new(host: Host) -> Self {
        Self { host, all: BTreeMap::new(), bound: (0, 0), names: 0, offsets_noted: 0, placement_noted: false, counts: Counts::default(), asked: Default::default() }
    }
    fn log(&self, text: Arguments) {
        let text = CString::new(text.to_string()).unwrap_or_default();
        // SAFETY: the promise of `fgo_buffers_create`, here and below.
        unsafe { (self.host.log)(text.as_ptr()) }
    }
    /// The buffer leaves the device. What was already done stays done when the device refuses the rest.
    fn retire(&mut self, id: u32, reasons: [&'static str; 3], place: u32) -> Result<(), Stop> {
        let Some(buffer) = self.all.get_mut(&id) else { return Ok(()) };
        if !buffer.only_a_name {
            // SAFETY: see `log`.
            unsafe {
                if buffer.mapped.is_some() {
                    done((self.host.unmap)(id), "", reasons[0], place)?;
                    buffer.mapped = None;
                }
                if buffer.access != 0 {
                    done((self.host.resident)(id, 0), "", reasons[1], place)?;
                    buffer.access = 0;
                }
                done((self.host.release)(id), "", reasons[2], place)?;
            }
        }
        self.all.remove(&id);
        Ok(())
    }
    /// One of the renderer's own commands; None: there is no renderer that takes them in order.
    fn command(&self, name: &CStr, arguments: [u64; 5]) -> Option<u32> {
        // SAFETY: see `log`.
        let status = unsafe { (self.host.command)(name.as_ptr(), &arguments) };
        (status != u32::MAX).then_some(status)
    }

    fn bind(&mut self, target: u32, id: u32) -> Result<Outcome, Stop> {
        if id == 0 {
            /* of any target: only this one is empty now */
            if self.bound.0 == target {
                self.bound.1 = 0;
            }
            return Ok(Outcome::Too);
        }
        if !matches!(target, 0x8892 | 0x8893 | 0x8a11 | 0x90d2) {
            return stop("RR04.buffer-bind-target", "unproved buffer binding target", target);
        }
        if !self.all.contains_key(&id) {
            return stop("RR04.buffer-bind-object", "unknown buffer binding", id);
        }
        if self.bound.1 != 0 && self.bound.0 != target {
            return stop("RR04.buffer-bind-multiple", "multiple buffer targets not implemented", target);
        }
        self.bound = (target, id);
        Ok(Outcome::Too)
    }
    fn delete(&mut self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let ids = m.general(RDX);
        if m.general(RCX) as u32 != 1 || ids == 0 {
            return stop("RR04.buffer-delete-contract", "buffer deletion count/pointer unsupported", slot);
        }
        let id: u32 = m.memory.get(ids);
        if id != 0 {
            if !self.all.contains_key(&id) {
                return Ok(Outcome::Pass);
            }
            self.retire(id, ["buffer deletion unmap failed", "buffer deletion residency end failed", "buffer deletion release failed"], slot)?;
        }
        leave(m);
        Ok(Outcome::Done)
    }
    fn unmap(&mut self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let id = m.general(RCX) as u32;
        let Some(buffer) = self.all.get_mut(&id).filter(|b| b.mapped.is_some()) else { return Ok(Outcome::Pass) };
        // SAFETY: see `log`.
        done(unsafe { (self.host.unmap)(id) }, "", "buffer unmap failed", slot)?;
        buffer.mapped = None;
        m.set_general(RAX, 1);
        leave(m);
        Ok(Outcome::Done)
    }
    fn map(&mut self, m: Machine, id: u32, slot: u32) -> Result<Outcome, Stop> {
        let (offset, bytes) = (m.general(RDX), m.general(R8));
        let Some(buffer) = self.all.get_mut(&id) else { return Ok(Outcome::Pass) };
        if m.general(R9) as u32 != 0x52 || !within(offset, bytes, buffer.bytes) || buffer.mapped.is_some() {
            return stop("RR04.buffer-map-contract", "buffer mapping flags/span unsupported", slot);
        }
        let mut at = ptr::null_mut();
        // SAFETY: see `log`.
        done(unsafe { (self.host.map)(id, offset, bytes, &mut at) }, "RR04.buffer-map-backend", "actual buffer mapping failed", slot)?;
        buffer.mapped = (!at.is_null()).then_some((offset, bytes));
        if offset != 0 {
            self.offsets_noted = self.offsets_noted.saturating_add(1);
            if self.offsets_noted <= 4 {
                say!(self, "GUEST BUFFER mapped at a non-zero offset: resource={id} offset={offset} bytes={bytes} (flushes are relative to it)");
            }
        }
        m.set_general(RAX, at as u64);
        leave(m);
        Ok(Outcome::Done)
    }
    /// New bytes for a part of a buffer.
    fn update(&self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let (id, offset, bytes, data) = (m.general(RCX) as u32, m.general(RDX), m.general(R8), m.general(R9));
        let Some(buffer) = self.all.get(&id) else { return Ok(Outcome::Pass) };
        if bytes == 0 {
            leave(m);
            return Ok(Outcome::Done);
        }
        let in_order = self.host.in_order != 0 && data != 0 && buffer.mapped.is_none() && within(offset, bytes, buffer.bytes);
        let status = in_order.then(|| self.command(c"glNamedBufferSubData", [id.into(), offset, bytes, data, 0])).flatten();
        let status = status.unwrap_or_else(|| {
            if data == 0 {
                return 1;
            }
            // SAFETY: see `log`; the bytes are the game's, as it said.
            unsafe { (self.host.write)(id, offset, data as *const c_void, bytes) }
        });
        done(status, "RR05.buffer-subdata", "buffer sub-data update failed", slot)?;
        leave(m);
        Ok(Outcome::Bridged)
    }
    /// The game has written into a part of what it has mapped; counted from the beginning of that.
    fn flush(&self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let (id, offset, bytes) = (m.general(RCX) as u32, m.general(RDX), m.general(R8));
        let Some((first, mapped)) = self.all.get(&id).and_then(|b| b.mapped) else { return Ok(Outcome::Pass) };
        /* The memory of a renderer with commands in order is coherent: nothing is left to do. To ask it would make this thread
           wait, hundreds of times an image, for all its commands. What those still read is the game's to respect, as always. */
        if bytes != 0 && !(self.host.in_order != 0 && within(offset, bytes, mapped)) {
            // SAFETY: see `log`.
            done(unsafe { (self.host.flush)(id, first.wrapping_add(offset), bytes) }, "RR04.buffer-flush", "mapped range announcement failed", slot)?;
        }
        leave(m);
        Ok(Outcome::Done)
    }
    fn copy(&self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let (from, to, read, write) = (m.general(RCX) as u32, m.general(RDX) as u32, m.general(R8), m.general(R9));
        let bytes: u64 = m.memory.get(m.stack() + 0x28);
        if bytes != 0 {
            let has = |id, offset| self.all.get(&id).is_some_and(|b| within(offset, bytes, b.bytes));
            let in_order = self.host.in_order != 0 && from != to && has(from, read) && has(to, write);
            let status = in_order.then(|| self.command(c"glCopyNamedBufferSubData", [from.into(), to.into(), read, write, bytes])).flatten();
            // SAFETY: see `log`.
            let status = status.unwrap_or_else(|| unsafe { (self.host.copy)(from, read, to, write, bytes) });
            done(status, "RR05.buffer-copy", "buffer to buffer copy failed", slot)?;
        }
        leave(m);
        Ok(Outcome::Bridged)
    }
    /// The device's own address of a buffer, which the game hands back to bind a part of it.
    fn address(&mut self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let (id, what, to) = (m.general(RCX) as u32, m.general(RDX) as u32, m.general(R8));
        if what != 0x8f1d || to == 0 {
            return stop("RR11.buffer-parameter", "unproved 64-bit buffer parameter", what);
        }
        if !self.all.contains_key(&id) {
            return stop("RR11.resource-address-object", "address query for unknown buffer", id);
        }
        let caller = in_image(m.memory.get(m.stack()));
        let mut about = [0; 3];
        // SAFETY: see `log`.
        let status = unsafe { (self.host.address)(id, &mut about) };
        let reason = if status == UNAVAILABLE { "native resource address mechanism unavailable on this device" } else { "native resource address query failed" };
        done(status, "RR11.resource-address-backend", reason, slot)?;
        let [address, bytes, generation] = about;
        m.memory.set(to, address);
        if self.counts.address_queries == 0 {
            self.counts.first_address_query = caller as u32;
        }
        self.counts.address_queries += 1;
        say!(self, "GUEST RESOURCE ADDRESS query ret={caller:x} buffer={id} bytes={bytes} generation={generation}: native device address issued (value private)");
        leave(m);
        Ok(Outcome::Bridged)
    }
    /// The device may use a buffer by its address from now on.
    fn reside(&mut self, m: Machine, slot: u32) -> Result<Outcome, Stop> {
        let (id, access) = (m.general(RCX) as u32, m.general(RDX) as u32);
        /* to read, to write, both */
        if !(0x88b8..=0x88ba).contains(&access) {
            return stop("RR11.resident-access", "unproved residency access", access);
        }
        let access = access - 0x88b7;
        let Some(buffer) = self.all.get_mut(&id) else { return stop("RR11.resident-object", "residency for unknown buffer", id) };
        // SAFETY: see `log`.
        done(unsafe { (self.host.resident)(id, access) }, "RR11.resident-backend", "native buffer residency failed", slot)?;
        self.counts.resident += u32::from(buffer.access == 0);
        buffer.access = access;
        leave(m);
        Ok(Outcome::Bridged)
    }
    fn call(&mut self, m: Machine, command: u32, slot: u32) -> Result<Outcome, Stop> {
        let first = m.general(RCX) as u32;
        match command {
            1 => self.bind(first, m.general(RDX) as u32),
            2 => self.delete(m, slot),
            3 => self.unmap(m, slot),
            4 => self.map(m, first, slot),
            5 if first != self.bound.0 => stop("", "unbound buffer mapping target", slot),
            5 => self.map(m, self.bound.1, slot),
            6 => self.update(m, slot),
            7 => self.flush(m, slot),
            8 => self.copy(m, slot),
            9 => self.address(m, slot),
            10 => self.reside(m, slot),
            _ => Ok(Outcome::Pass),
        }
    }

    /// Whether a new buffer can lie in the device's own memory. The game's storage flags: 0x10 it is updated by commands, 0x20
    /// it is mapped to write, 0x40 to read, 0x80 for long. One without any of the last three is never mapped.
    fn on_the_device(&self, flags: u32) -> bool {
        match self.host.device_memory {
            1 => flags & 0xf0 == 0,
            2 => flags & 0xe0 == 0,
            _ => false,
        }
    }
    /// The game's object keeps its buffer's name, flags and size.
    fn make(&mut self, m: Machine) -> Result<Outcome, Stop> {
        let (object, data, bytes, flags) = (m.general(RCX), m.general(RDX), m.general(R8), m.general(R9) as u32);
        let memory = m.memory;
        let caller = in_image(memory.get(m.stack()));
        if object == 0 || bytes > i32::MAX as u64 {
            say!(self, "GUEST BUFFER creator contract: impl={object:x} data={data:x} bytes={bytes} flags={flags:x} ret={caller:x}");
            return stop("RR04.buffer-create-contract", "buffer creator size/flags unsupported", MAKE);
        }
        let old: u32 = memory.get(object + 0x1c);
        if old != 0 {
            if !self.all.contains_key(&old) {
                return stop("RR04.buffer-recreate-object", "buffer recreation of unknown object", old);
            }
            self.retire(old, ["buffer recreation unmap failed", "buffer recreation residency end failed", "buffer recreation release failed"], MAKE)?;
            memory.set(object + 0x1c, 0u32);
        }
        let keep = |id: u32| {
            memory.set(object + 0x1c, id);
            memory.set(object + 0x30, flags);
            memory.set(object + 0x38, bytes);
            leave(m);
        };
        if bytes == 0 {
            self.names += 1;
            let id = NAMES + self.names;
            self.all.insert(id, Buffer { only_a_name: true, ..Buffer::default() });
            keep(id);
            return Ok(Outcome::Bridged);
        }
        if !self.placement_noted {
            self.placement_noted = true;
            let which = match self.host.device_memory {
                0 => "no guest buffer",
                1 => "immutable guest buffers (flags 0)",
                _ => "every unmappable guest buffer",
            };
            say!(self, "portable.gfx.buffer_placement GPU-local storage for {which}");
        }
        let mut id = 0;
        // SAFETY: see `log`.
        let mut create = |visible: bool| unsafe { (self.host.create)(bytes, visible.into(), &mut id) };
        let on_the_device = self.on_the_device(flags);
        let mut status = create(!on_the_device);
        if status == UNAVAILABLE && on_the_device {
            status = create(true);
        }
        if status != 0 {
            // SAFETY: see `log`.
            let pass = unsafe { (self.host.pass)() };
            say!(self, "GUEST BUFFER creation refused by the device: status {status}, bytes={bytes} flags={flags:x} caller ret={caller:x} pass={pass}");
            // SAFETY: see `log`.
            unsafe { (self.host.refused)() };
            return stop("RR04.buffer-create-backend", "actual persistent GPU buffer creation failed", MAKE);
        }
        self.all.insert(id, Buffer { bytes, ..Buffer::default() });
        let asked = &mut self.asked[(flags >> 4) as usize & 15][usize::from(data != 0)];
        *asked = (asked.0 + 1, asked.1 + bytes);
        if data != 0 {
            for at in (0..bytes).step_by(PIECE as usize) {
                // SAFETY: see `log`; the bytes are the game's, as it said.
                let status = unsafe { (self.host.write)(id, at, (data + at) as *const c_void, PIECE.min(bytes - at)) };
                done(status, "", "initial GPU buffer upload failed", MAKE)?;
            }
        }
        self.counts.created += 1;
        if self.counts.created <= 8 {
            say!(self, "GUEST BUFFER actual backend object fromc09df0: bytes={bytes} flags={flags:x} resource={id}");
        }
        keep(id);
        Ok(Outcome::Bridged)
    }

    fn asked(&self) -> String {
        let mut text = String::new();
        for (flags, both) in self.asked.iter().enumerate() {
            for (&(count, bytes), data) in both.iter().zip(["", " +data"]).filter(|((count, _), _)| *count != 0) {
                let flags = if flags == 0 { "0".into() } else { format!("{:#x}", flags << 4) };
                let _ = write!(text, " flags {flags}{data}: {count} ({:.1} MiB);", bytes as f64 / 1048576.0);
            }
        }
        text
    }
    fn end(&mut self) -> Result<(), Stop> {
        while let Some((&id, _)) = self.all.first_key_value() {
            self.retire(id, [""; 3], 0)?;
        }
        Ok(())
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// `to` is writable.
    unsafe fn answer(outcome: Result<Outcome, Stop>, to: *mut CStop) -> u32 {
        fn text<const N: usize>(from: &str) -> [u8; N] {
            std::array::from_fn(|i| if i + 1 < N { from.as_bytes().get(i).copied().unwrap_or(0) } else { 0 })
        }
        match outcome {
            Ok(outcome) => outcome as u32,
            Err(stop) => {
                // SAFETY: the caller's.
                unsafe { to.write(CStop { symbol: text(stop.symbol), reason: text(stop.reason), detail: stop.detail }) };
                STOPPED
            }
        }
    }
    /// # Safety
    /// The host's functions are what `guest_buffers.h` says, until `fgo_buffers_destroy`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_create(host: *const Host) -> *mut Buffers {
        // SAFETY: the caller's.
        Box::into_raw(Box::new(Buffers::new(unsafe { *host })))
    }
    /// # Safety
    /// `b` is null or from `fgo_buffers_create`, and not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_destroy(b: *mut Buffers) {
        if !b.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(b) });
        }
    }
    /// # Safety
    /// `b` is from `fgo_buffers_create` and used by no other thread now; `out` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_counts_get(b: *const Buffers, out: *mut Counts) {
        // SAFETY: the caller's.
        unsafe { out.write(Counts { entries: (*b).all.len() as u32, ..(*b).counts }) }
    }
    /// # Safety
    /// `b` as in `fgo_buffers_counts_get`; `cpu` is the calling thread's state, whose stack begins with a return address and
    /// has the command's arguments; `to` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_call(b: *mut Buffers, cpu: *mut Cpu, command: u32, slot: u32, to: *mut CStop) -> u32 {
        // SAFETY: the caller's.
        unsafe { answer((*b).call(Machine::new(cpu), command, slot), to) }
    }
    /// # Safety
    /// As `fgo_buffers_call`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_make(b: *mut Buffers, cpu: *mut Cpu, to: *mut CStop) -> u32 {
        // SAFETY: the caller's.
        unsafe { answer((*b).make(Machine::new(cpu)), to) }
    }
    /// # Safety
    /// `b` as in `fgo_buffers_counts_get`; `capacity` bytes can be written at `to`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_asked(b: *const Buffers, to: *mut u8, capacity: u32) -> u32 {
        // SAFETY: the caller's.
        let text = unsafe { (*b).asked() };
        let bytes = text.len().min((capacity as usize).saturating_sub(1));
        if capacity != 0 {
            // SAFETY: the caller's.
            unsafe {
                to.copy_from_nonoverlapping(text.as_ptr(), bytes);
                to.add(bytes).write(0);
            }
        }
        bytes as u32
    }
    /// # Safety
    /// `b` as in `fgo_buffers_counts_get`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_buffers_end(b: *mut Buffers) -> u32 {
        // SAFETY: the caller's.
        let ended = unsafe { (*b).end() };
        if ended.is_ok() { 0 } else { crate::Status::IoError as u32 }
    }
}
