//! The owned input, deck, cabinet outputs and message channel (contract: `src/runtime/devices.h`), and the virtual devices
//! the game sees over them (contract: `src/runtime/device_service.h`). No physical device, credential or network here.
use crate::{Status, blob::Result};
use std::{
    cell::UnsafeCell,
    ffi::c_void,
    sync::atomic::{AtomicU32, Ordering},
};

const MAX_TOUCHES: usize = 4;
const MAX_CARDS: usize = 30;
const CHANNEL_CAPACITY: u32 = 16;
const MAX_PAYLOAD: usize = 256;
const ORDINARY_BUTTONS: u64 = 255;

/// `fgo_image`.
#[repr(C)]
pub struct Image {
    pub width: u32,
    pub height: u32,
    pub rgba: *const u8,
    pub byte_count: u64,
}
impl Image {
    pub fn valid(&self) -> bool {
        self.width != 0 && self.height != 0 && !self.rgba.is_null() && (u64::from(self.width) * u64::from(self.height)).checked_mul(4) == Some(self.byte_count)
    }
}
/// `fgo_touch`.
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq)]
pub struct Touch {
    pub id: u32,
    pub active: u32,
    pub x: u16,
    pub y: u16,
}
/// `fgo_input_snapshot`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Touches {
    pub sequence: u64,
    pub buttons: u64,
    pub touch_count: u32,
    pub touches: [Touch; MAX_TOUCHES],
    pub(crate) zero: u32,
}
impl Touches {
    fn valid(&self) -> bool {
        let Some((used, free)) = self.touches.split_at_checked(self.touch_count as usize) else { return false };
        self.buttons & !ORDINARY_BUTTONS == 0
            && free.iter().all(|t| *t == Touch::default())
            && used.iter().enumerate().all(|(i, t)| t.active == 1 && used[..i].iter().all(|other| other.id != t.id))
    }
}
/// `fgo_deck_snapshot`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Cards {
    pub(crate) sequence: u64,
    pub(crate) card_count: u32,
    pub(crate) logical_ids: [u32; MAX_CARDS],
    pub(crate) zero: u32,
}
impl Cards {
    fn valid(&self) -> bool {
        self.logical_ids.split_at_checked(self.card_count as usize).is_some_and(|(used, free)| used.iter().all(|&id| id != 0) && free.iter().all(|&id| id == 0))
    }
}
/// The latest snapshot of something, if one was given; sequences only grow.
pub struct Latest<T>(Option<T>);
impl<T> Default for Latest<T> {
    fn default() -> Self {
        Self(None)
    }
}
impl<T: Copy> Latest<T> {
    fn put(&mut self, next: T, valid: bool, sequence: fn(&T) -> u64) -> Status {
        if !valid || self.0.as_ref().is_some_and(|old| sequence(&next) <= sequence(old)) {
            return Status::Invalid;
        }
        self.0 = Some(next);
        Status::Ok
    }
    pub fn get(&self) -> Result<T> {
        self.0.ok_or(Status::Unavailable)
    }
}
impl Input {
    pub fn feed(&mut self, next: Touches) -> Status {
        let valid = next.valid();
        self.put(next, valid, |s| s.sequence)
    }
}
/// `fgo_input`.
pub type Input = Latest<Touches>;
/// `fgo_deck`.
pub type Deck = Latest<Cards>;

type SetIndicators = unsafe extern "C" fn(*mut c_void, u64) -> u32;
type Print = unsafe extern "C" fn(*mut c_void, *const Image) -> u32;
/// `fgo_cabinet_config`; `fgo_cabinet` holds one.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Cabinet {
    indicator_mask: u64,
    set_indicators: Option<SetIndicators>,
    print_owned_image: Option<Print>,
    user: *mut c_void,
}

/// `fgo_message`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Message {
    version: u32,
    kind: u32,
    payload_size: u32,
    zero: u32,
    sequence: u64,
    payload: [u8; MAX_PAYLOAD],
}
impl Message {
    const EMPTY: Self = Self { version: 0, kind: 0, payload_size: 0, zero: 0, sequence: 0, payload: [0; MAX_PAYLOAD] };
}
/// `fgo_channel`: one thread sends, one receives. `head` and `tail` count messages; a slot between them is the receiver's,
/// any other one the sender's.
pub struct Channel {
    head: AtomicU32,
    tail: AtomicU32,
    slots: [UnsafeCell<Message>; CHANNEL_CAPACITY as usize],
}
impl Channel {
    pub fn new() -> Box<Self> {
        Box::new(Self { head: AtomicU32::new(0), tail: AtomicU32::new(0), slots: [const { UnsafeCell::new(Message::EMPTY) }; CHANNEL_CAPACITY as usize] })
    }
    fn slot(&self, n: u32) -> *mut Message {
        self.slots[(n % CHANNEL_CAPACITY) as usize].get()
    }
    /// Called by one thread at a time.
    fn send(&self, m: &Message) -> Status {
        const VERSION: u32 = 1;
        let Some(payload) = m.payload.get(..m.payload_size as usize).filter(|_| m.version == VERSION && (1..=4).contains(&m.kind)) else { return Status::Invalid };
        let head = self.head.load(Ordering::Relaxed);
        if head.wrapping_sub(self.tail.load(Ordering::Acquire)) >= CHANNEL_CAPACITY {
            return Status::Unavailable;
        }
        let mut copy = Message { payload: [0; MAX_PAYLOAD], zero: 0, ..*m };
        copy.payload[..payload.len()].copy_from_slice(payload);
        // SAFETY: the slot at `head` is not visible to the receiver until the store below, and there is one sender.
        unsafe { self.slot(head).write(copy) };
        self.head.store(head.wrapping_add(1), Ordering::Release);
        Status::Ok
    }
    /// Called by one thread at a time.
    fn receive(&self) -> Result<Message> {
        let tail = self.tail.load(Ordering::Relaxed);
        if tail == self.head.load(Ordering::Acquire) {
            return Err(Status::Unavailable);
        }
        // SAFETY: the sender published this slot and takes it back only after the store below; there is one receiver.
        let message = unsafe { self.slot(tail).read() };
        self.tail.store(tail.wrapping_add(1), Ordering::Release);
        Ok(message)
    }
}

const KINDS: usize = 5;
const TOUCH: usize = 0;
const LED: usize = 1;
const NFC: usize = 2;
const RFID: usize = 3;
const PRINTER: usize = 4;
#[derive(Clone, Copy, PartialEq)]
#[repr(u32)]
enum State {
    Stopped = 0,
    Pending = 1,
    Ready = 2,
    Error = 3,
    Absent = 4,
}
/// `fgo_device_service_desc`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ServiceDesc {
    pub(crate) interface_version: u32,
    pub(crate) device_mask: u32,
    pub(crate) touch_width: u32,
    pub(crate) touch_height: u32,
    pub(crate) led_mask: u64,
    pub(crate) input: *const Input,
    pub(crate) deck: *const Deck,
    pub(crate) set_owned_leds: Option<SetIndicators>,
    pub(crate) print_owned_image: Option<Print>,
    pub(crate) output_user: *mut c_void,
}
impl ServiceDesc {
    fn has(&self, id: usize) -> bool {
        self.device_mask >> id & 1 != 0
    }
    fn valid(&self) -> bool {
        let side = 1..=65535;
        self.interface_version == 1
            && self.device_mask >> KINDS == 0
            && (!self.has(TOUCH) || (!self.input.is_null() && side.contains(&self.touch_width) && side.contains(&self.touch_height)))
            && (!self.has(RFID) || !self.deck.is_null())
            && (!self.has(LED) || self.led_mask != 0)
    }
}
/// `fgo_device_status`.
#[repr(C)]
pub struct DeviceStatus {
    pub(crate) device: u32,
    pub(crate) state: u32,
    pub(crate) width: u32,
    pub(crate) height: u32,
    pub(crate) status: u32,
    pub(crate) zero: u32,
    pub(crate) leds: u64,
    pub(crate) led_mask: u64,
    pub(crate) reader_present: u32,
    pub(crate) zero2: u32,
}
/// `fgo_device_reader_snapshot`.
#[repr(C)]
pub struct Reader {
    reader_present: u32,
    card_present: u32,
    deck: Cards,
}
/// `fgo_device_service_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct ServiceStats {
    begins: u64,
    polls: u64,
    led_updates: u64,
    printed_jobs: u64,
    errors: u64,
}
/// `fgo_device_service`.
pub struct Service {
    config: ServiceDesc,
    /// An output callback runs: nothing may call back in.
    busy: bool,
    devices: [(State, Status); KINDS],
    leds: u64,
    stats: ServiceStats,
}
impl Service {
    fn stop(&mut self) {
        self.devices = std::array::from_fn(|i| (if self.config.has(i) { State::Stopped } else { State::Absent }, Status::Unavailable));
    }
    fn ready(&self, id: usize) -> Result<()> {
        match self.devices[id] {
            (State::Ready, _) => Ok(()),
            (State::Error, status) => Err(status),
            _ => Err(Status::Unavailable),
        }
    }
    /// A failure other than "not now" stays with the device until it is stopped.
    fn note<T>(&mut self, id: usize, result: Result<T>) -> Result<T> {
        if let Err(status) = result.as_ref().map(|_| ()).map_err(|&s| s)
            && status != Status::Unavailable
        {
            self.devices[id] = (State::Error, status);
            self.stats.errors += 1;
        }
        result
    }
    fn begin(&mut self, id: usize) -> Result<()> {
        match self.devices[id] {
            _ if !self.config.has(id) => return Err(Status::Unavailable),
            (State::Error, status) => return Err(status),
            (State::Ready, _) => {}
            _ => self.devices[id] = (State::Pending, Status::Unavailable),
        }
        self.stats.begins += 1;
        Ok(())
    }
    /// A reader, the LEDs and the printer are there once they are configured; touch also needs a first input.
    fn poll(&mut self, id: usize) -> Result<()> {
        self.stats.polls += 1;
        match self.devices[id] {
            (State::Error, status) => return Err(status),
            (State::Stopped | State::Absent, _) => return Err(Status::Unavailable),
            _ => {}
        }
        let found = if id == TOUCH { self.touches().map(|_| ()) } else { Ok(()) };
        match found {
            Ok(()) => self.devices[id] = (State::Ready, Status::Ok),
            Err(Status::Unavailable) => self.devices[id] = (State::Pending, Status::Unavailable),
            Err(_) => {}
        }
        self.note(id, found)
    }
    fn touches(&self) -> Result<Touches> {
        // SAFETY: lent by the owner for the life of the service (device_service.h), non-null when touch is configured.
        unsafe { self.config.input.as_ref() }.ok_or(Status::Invalid)?.get()
    }
    fn read_touch(&mut self) -> Result<Touches> {
        self.ready(TOUCH)?;
        let found = self.touches();
        self.note(TOUCH, found)
    }
    /// The NFC reader never has a card: the cards of the owned deck are the RFID reader's.
    fn read_reader(&mut self, id: usize) -> Result<Reader> {
        self.ready(id)?;
        let mut deck = Cards::default();
        if id == RFID {
            // SAFETY: as in `touches`, non-null when RFID is configured.
            let found = unsafe { self.config.deck.as_ref() }.ok_or(Status::Invalid).and_then(Latest::get);
            deck = self.note(id, found)?;
        }
        Ok(Reader { reader_present: 1, card_present: u32::from(deck.card_count != 0), deck })
    }
    fn status(&self, id: usize) -> DeviceStatus {
        let c = &self.config;
        let when = |kind: usize, value: u64| if id == kind && c.has(id) { value } else { 0 };
        DeviceStatus {
            device: id as u32,
            state: self.devices[id].0 as u32,
            width: when(TOUCH, c.touch_width.into()) as u32,
            height: when(TOUCH, c.touch_height.into()) as u32,
            status: self.devices[id].1 as u32,
            zero: 0,
            leds: when(LED, self.leds),
            led_mask: when(LED, c.led_mask),
            reader_present: (matches!(id, NFC | RFID) && c.has(id)).into(),
            zero2: 0,
        }
    }
}

pub(crate) mod ffi {
    use super::*;

    unsafe fn made<T>(value: Box<T>, out: *mut *mut T) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the promise of the functions below.
        unsafe { out.write(Box::into_raw(value)) };
        Status::Ok
    }
    unsafe fn dropped<T>(p: *mut T) {
        if !p.is_null() {
            // SAFETY: from `made`, not used afterwards.
            drop(unsafe { Box::from_raw(p) });
        }
    }
    unsafe fn give<T>(found: Option<Result<T>>, out: *mut T) -> Status {
        match found {
            // SAFETY: the promise of the functions below.
            Some(found) if !out.is_null() => found.map(|v| unsafe { out.write(v) }).into(),
            _ => Status::Invalid,
        }
    }

    /// # Safety
    /// Every function here: pointers are null or valid, objects come from their create function, and each object is used by
    /// one thread at a time (a channel: by one sender and one receiver).
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_input_create(out: *mut *mut Input) -> Status {
        // SAFETY: the caller's promise.
        unsafe { made(Box::default(), out) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_input_feed(input: *mut Input, snapshot: *const Touches) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (input.as_mut(), snapshot.as_ref()) } {
            (Some(input), Some(s)) => input.feed(Touches { zero: 0, ..*s }),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_input_poll(input: *const Input, out: *mut Touches) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(input.as_ref().map(Latest::get), out) }
    }
    /// # Safety
    /// See `fgo_input_create`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_input_destroy(input: *mut Input) {
        // SAFETY: the caller's promise.
        unsafe { dropped(input) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_deck_create(out: *mut *mut Deck) -> Status {
        // SAFETY: the caller's promise.
        unsafe { made(Box::default(), out) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_deck_publish(deck: *mut Deck, snapshot: *const Cards) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (deck.as_mut(), snapshot.as_ref()) } {
            (Some(deck), Some(s)) => deck.put(Cards { zero: 0, ..*s }, s.valid(), |s| s.sequence),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_deck_read(deck: *const Deck, out: *mut Cards) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(deck.as_ref().map(Latest::get), out) }
    }
    /// # Safety
    /// See `fgo_input_create`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_deck_destroy(deck: *mut Deck) {
        // SAFETY: the caller's promise.
        unsafe { dropped(deck) }
    }

    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_create(config: *const Cabinet, out: *mut *mut Cabinet) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            config.as_ref().map_or(Status::Invalid, |c| made(Box::new(*c), out))
        }
    }
    /// # Safety
    /// See `fgo_input_create`; the callback of the configuration works.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_set_indicators(cabinet: *const Cabinet, indicators: u64) -> u32 {
        // SAFETY: the caller's promise; the configuration is copied, so the callback may use the cabinet.
        unsafe {
            let Some(c) = cabinet.as_ref().copied() else { return Status::Invalid as u32 };
            match c.set_indicators {
                Some(set) if indicators & !c.indicator_mask == 0 => set(c.user, indicators),
                _ => Status::Unavailable as u32,
            }
        }
    }
    /// # Safety
    /// See `fgo_cabinet_set_indicators`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_print(cabinet: *const Cabinet, image: *const Image) -> u32 {
        // SAFETY: as in `fgo_cabinet_set_indicators`.
        unsafe {
            let (Some(c), true) = (cabinet.as_ref().copied(), image.as_ref().is_some_and(Image::valid)) else { return Status::Invalid as u32 };
            c.print_owned_image.map_or(Status::Unavailable as u32, |print| print(c.user, image))
        }
    }
    /// # Safety
    /// See `fgo_input_create`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_cabinet_destroy(cabinet: *mut Cabinet) {
        // SAFETY: the caller's promise.
        unsafe { dropped(cabinet) }
    }

    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_channel_create(out: *mut *mut Channel) -> Status {
        // SAFETY: the caller's promise.
        unsafe { made(Channel::new(), out) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_channel_send(channel: *const Channel, message: *const Message) -> Status {
        // SAFETY: the caller's promise.
        unsafe { channel.as_ref().zip(message.as_ref()).map_or(Status::Invalid, |(c, m)| c.send(m)) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_channel_receive(channel: *const Channel, out: *mut Message) -> Status {
        if out.is_null() {
            return Status::Invalid; /* before a message is taken */
        }
        // SAFETY: the caller's promise.
        unsafe { give(channel.as_ref().map(Channel::receive), out) }
    }
    /// # Safety
    /// See `fgo_input_create`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_channel_destroy(channel: *mut Channel) {
        // SAFETY: the caller's promise.
        unsafe { dropped(channel) }
    }

    /// The service when no output callback of it runs, and a device number.
    unsafe fn service<'a>(s: *mut Service, id: u32) -> Option<(&'a mut Service, usize)> {
        // SAFETY: the caller's promise; the busy flag is read before a reference is made, because a callback of
        // `with_output` may come back here while the service waits for it.
        unsafe { (!s.is_null() && !(&raw const (*s).busy).read() && (id as usize) < KINDS).then(|| (&mut *s, id as usize)) }
    }
    /// Runs an output callback without a reference to the service held, then notes its result.
    unsafe fn with_output(s: *mut Service, id: usize, call: impl FnOnce(*mut c_void) -> u32) -> Result<()> {
        // SAFETY: as in `service`.
        unsafe {
            (*s).busy = true;
            let raw = call((*s).config.output_user);
            (*s).busy = false;
            (*s).note(id, Status::check(raw))
        }
    }
    /// # Safety
    /// See `fgo_input_create`; the input and the deck of `desc` outlive the service.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_create(desc: *const ServiceDesc, out: *mut *mut Service) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            let Some(config) = desc.as_ref().filter(|d| d.valid()).copied() else { return Status::Invalid };
            let mut s = Box::new(Service { config, busy: false, devices: [(State::Stopped, Status::Unavailable); KINDS], leds: 0, stats: ServiceStats::default() });
            s.stop();
            made(s, out)
        }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_begin(s: *mut Service, id: u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { service(s, id) }.map_or(Status::Invalid, |(s, id)| s.begin(id).into())
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_poll(s: *mut Service, id: u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { service(s, id) }.map_or(Status::Invalid, |(s, id)| s.poll(id).into())
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_status(s: *mut Service, id: u32, out: *mut DeviceStatus) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(service(s, id).map(|(s, id)| Ok(s.status(id))), out) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_read_touch(s: *mut Service, out: *mut Touches) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(service(s, 0).filter(|_| !out.is_null()).map(|(s, _)| s.read_touch()), out) }
    }
    /// # Safety
    /// See `fgo_input_create`; the callback of the configuration works.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_set_leds(s: *mut Service, leds: u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some((service, _)) = service(s, 0) else { return Status::Invalid };
            if let Err(status) = service.ready(LED) {
                return status;
            }
            if leds & !service.config.led_mask != 0 {
                return Status::Unavailable;
            }
            if let Some(set) = service.config.set_owned_leds
                && let Err(status) = with_output(s, LED, |user| set(user, leds))
            {
                return status;
            }
            (*s).leds = leds;
            (*s).stats.led_updates += 1;
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_read_reader(s: *mut Service, id: u32, out: *mut Reader) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(service(s, id).filter(|&(_, id)| matches!(id, NFC | RFID) && !out.is_null()).map(|(s, id)| s.read_reader(id)), out) }
    }
    /// # Safety
    /// See `fgo_device_service_set_leds`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_print(s: *mut Service, image: *const Image) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some((service, _)) = service(s, 0) else { return Status::Invalid };
            if let Err(status) = service.ready(PRINTER) {
                return status;
            }
            if !image.as_ref().is_some_and(Image::valid) {
                return Status::Invalid;
            }
            let Some(print) = service.config.print_owned_image else { return Status::Unavailable };
            if let Err(status) = with_output(s, PRINTER, |user| print(user, image)) {
                return status;
            }
            (*s).stats.printed_jobs += 1;
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_stats_get(s: *mut Service, out: *mut ServiceStats) -> Status {
        // SAFETY: the caller's promise.
        unsafe { give(service(s, 0).map(|(s, _)| Ok(s.stats)), out) }
    }
    /// # Safety
    /// See `fgo_input_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_stop(s: *mut Service) -> Status {
        // SAFETY: the caller's promise.
        unsafe { service(s, 0) }.map_or(Status::Invalid, |(s, _)| {
            s.stop();
            Status::Ok
        })
    }
    /// # Safety
    /// See `fgo_input_create`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_device_service_destroy(s: *mut Service) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            if service(s, 0).is_none() {
                return Status::Invalid;
            }
            dropped(s);
        }
        Status::Ok
    }
}
