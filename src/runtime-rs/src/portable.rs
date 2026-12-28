//! The bridge between the owned host and the game's own code (contracts: `src/guest/boot/portable_mode.h`,
//! `portable_bootstrap.h`, `portable_capabilities.h`, `portable_input.h`): where the game's start is, the last steps of it,
//! the cabinet functions it may use (none of the protected ones), and the player's input in the game's own record.
use crate::{
    Status,
    blob::Result,
    devices::{Input, Touch, Touches},
    engine::{POINTER_DOWN, POINTER_MOVE, POINTER_RESET, POINTER_UP, Pointer},
    game_input::Frame,
};
use std::ffi::c_void;

/// `fgo_portable_memory`: borrowed, coherent reads of the game's memory.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Memory {
    image_base: u64,
    executor: *mut c_void,
    read: Option<unsafe extern "C" fn(*mut c_void, u64, *mut c_void, u32) -> u32>,
}
impl Memory {
    fn bytes<const N: usize>(&self, address: u64) -> Result<[u8; N]> {
        let read = self.read.ok_or(Status::Invalid)?;
        let mut out = [0; N];
        // SAFETY: the owner's reader, with a place for the N bytes it is asked for.
        Status::check(unsafe { read(self.executor, address, out.as_mut_ptr().cast(), N as u32) })?;
        Ok(out)
    }
    /// An address in the game's image; it has room for the highest one used, LAST.
    fn image(&self, offset: u64) -> Result<u64> {
        self.image_base.checked_add(offset).ok_or(Status::Invalid)
    }
}

/// `fgo_portable_mode_view`: where the game's own state machine is.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct ModeView {
    main: u32,
    sub: u32,
    sub_phase: u32,
    sub_exit_done: u32,
    main_exit_done: u32,
    main_request_pending: u32,
    sub_request_pending: u32,
    data_task_present: u32,
    data_task_state: u32,
}
impl ModeView {
    /// Fills `self` as it goes: after a failed read, what was read before it stays.
    fn read(&mut self, m: &Memory) -> Result<()> {
        const CONTROLLER: u64 = 0x1c1_59f0;
        const DATA_TASK: u64 = 0x1c7_bd08;
        m.image(DATA_TASK + 8)?;
        let c = m.image(CONTROLLER)?;
        *self = Self::default();
        let number = |at: u64| m.bytes(c + at).map(u32::from_le_bytes);
        let flag = |at: u64| m.bytes(c + at).map(|[b]| u32::from(b));
        self.main = number(0)?;
        self.sub = number(0x38)?;
        self.sub_phase = number(0x54)?;
        self.sub_exit_done = flag(0x58)?;
        self.main_exit_done = flag(0x20)?;
        self.main_request_pending = flag(0x18)?;
        self.sub_request_pending = flag(0x48)?;
        let task = u64::from_le_bytes(m.bytes(m.image(DATA_TASK)?)?);
        if task != 0 {
            let state = task.checked_add(0x114).ok_or(Status::Invalid)? - 4;
            self.data_task_present = 1;
            self.data_task_state = m.bytes(state).map(u32::from_le_bytes)?;
        }
        Ok(())
    }
    /// Phase 2 only comes after the game's own test said that its data is there; the task's state 12 confirms it.
    fn start_is_over(&self) -> bool {
        let quiet = [self.main, self.sub, self.sub_exit_done, self.main_exit_done, self.main_request_pending, self.sub_request_pending].iter().all(|&v| v == 0);
        quiet && self.sub_phase == 2 && self.data_task_present != 0 && self.data_task_state == 12
    }
}

/// `fgo_portable_options`
#[repr(C)]
pub struct Options {
    start_closing_task: u32,
    title_service_enabled: u32,
}
impl Options {
    fn valid(&self) -> bool {
        self.start_closing_task <= 1 && self.title_service_enabled == 0
    }
}
/// `fgo_portable_guest`
#[repr(C)]
pub struct Guest {
    memory: Memory,
    /// Calls a function of the game from inside one of its own.
    call: Option<unsafe extern "C" fn(*mut c_void, u64, *const u64, u32, *mut u64) -> u32>,
    note: Option<unsafe extern "C" fn(*mut c_void, u32, u32)>,
}
impl Guest {
    fn call(&self, address: u64, arguments: &[u64]) -> Result<u64> {
        let call = self.call.ok_or(Status::Invalid)?;
        let mut result = 0;
        // SAFETY: the owner's function, with the arguments it is told about and one result.
        Status::check(unsafe { call(self.memory.executor, address, arguments.as_ptr(), arguments.len() as u32, &mut result) })?;
        Ok(result)
    }
    fn call_image(&self, offset: u64, arguments: &[u64]) -> Result<u64> {
        self.call(self.memory.image(offset)?, arguments)
    }
    fn note(&self, step: u32, what: u32) {
        if let Some(note) = self.note {
            // SAFETY: the owner's function.
            unsafe { note(self.memory.executor, step, what) }
        }
    }
}
const SKIPPED: u32 = 0;
const STARTED: u32 = 1;
const DONE: u32 = 2;
const FAILED: u32 = 3;
const STEPS: usize = 10;
/// `fgo_portable_tail`: what became of the last steps of the start.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Tail {
    started: u32,
    completed: u32,
    failed: u32,
    executions: u32,
    step: u32,
    steps_done: u32,
    calls: [u32; STEPS],
    order: [u32; STEPS],
    order_count: u32,
}
/// The game's functions for them, in its order.
const TAIL: [u64; STEPS] = [0xdd57f0, 0xdc4590, 0x271e00, 0x3cd5a0, 0xdd12f0, 0xdd5f10, 0xa9fe50, 0xb05330, 0xde1080, 0x27ecd0];
const CLOSING_TASK: usize = 3;
const TITLE_SERVICE_FLAG: u64 = 0x1f1_c611;

fn tail_due(g: &Guest, started: bool) -> Result<bool> {
    if started {
        return Ok(false);
    }
    let mut view = ModeView::default();
    view.read(&g.memory)?;
    Ok(view.start_is_over())
}
fn tail_step(g: &Guest, o: &Options, i: usize) -> Result<()> {
    let run = |arguments: &[u64]| g.call_image(TAIL[i], arguments);
    match i {
        0 => run(&[0, 1])?,
        2 => run(&[g.call_image(0x271d50, &[])?])?,
        7 => {
            let [enabled] = g.memory.bytes(g.memory.image(TITLE_SERVICE_FLAG)?)?;
            if u32::from(enabled) != o.title_service_enabled {
                return Err(Status::Unavailable);
            }
            run(&[])?
        }
        8 => {
            /* it gives an object, whose second method starts it */
            let read = |address| g.memory.bytes(address).map(u64::from_le_bytes);
            let there = |value: u64| if value == 0 { Err(Status::Unavailable) } else { Ok(value) };
            let object = there(run(&[])?)?;
            let methods = read(object)?;
            let second = methods.checked_add(8).filter(|_| methods != 0).ok_or(Status::Invalid)?;
            g.call(there(read(second)?)?, &[object])?
        }
        9 => run(&[1])?,
        _ => run(&[])?,
    };
    Ok(())
}

/// `fgo_capability_record`: the cabinet's choices, as the game stores them.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Capabilities {
    lan_install_server: u8,
    usb_io: u8,
    aime: u8,
    aime_high_baudrate: u8,
    emoney: u8,
    aimepay: u8,
    allnet_accounting: u8,
    lan_install: u8,
    net_delivery: u8,
    free_play_override: u8,
    coin_to_credit_override: u8,
    location_router_directly: u8,
}
const FREE_PLAY_FORCED_OFF: u8 = 1;
const FREE_PLAY_FORCED_ON: u8 = 2;
impl Capabilities {
    fn valid(&self) -> bool {
        let flags = [
            self.lan_install_server, self.usb_io, self.aime, self.aime_high_baudrate, self.emoney, self.aimepay, self.allnet_accounting, self.lan_install, self.net_delivery,
            self.location_router_directly,
        ];
        flags.iter().all(|&f| f <= 1) && self.free_play_override <= FREE_PLAY_FORCED_ON && self.coin_to_credit_override <= 3
    }
    /// What the game itself would ask for.
    fn of_title(lan_install_server: u8) -> Result<Self> {
        let server = if lan_install_server <= 1 { lan_install_server } else { return Err(Status::Invalid) };
        Ok(Self {
            lan_install_server: server,
            usb_io: 1,
            aime: 1,
            aime_high_baudrate: 1,
            emoney: 1,
            aimepay: 1,
            allnet_accounting: 1,
            lan_install: 1,
            net_delivery: server,
            free_play_override: FREE_PLAY_FORCED_OFF,
            coin_to_credit_override: 0,
            location_router_directly: 1,
        })
    }
    /// The same without everything that belongs to a cabinet and its services; nothing can turn it on again.
    fn restricted(self) -> Self {
        Self { usb_io: 0, aime: 0, aime_high_baudrate: 0, emoney: 0, aimepay: 0, allnet_accounting: 0, lan_install: 0, net_delivery: 0, ..self }
    }
}
/// `fgo_portable_capabilities`
#[repr(C)]
#[derive(PartialEq)]
pub struct Product {
    version: u32,
    profile: u32,
}
const PRODUCT: Product = Product { version: 1, profile: 3 };

const QUEUE: usize = 32;
const RECORD_BYTES: u32 = 0x150;
/// The game's flags for its touch.
const TOUCHING: u32 = 1;
const JUST_TOUCHED: u32 = 3;
const JUST_LEFT: u32 = 4;
/// `fgo_portable_input`: the mouse as the game's one finger, one event for each of its frames.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct PointerInput {
    queue: [Pointer; QUEUE],
    input: *mut Input,
    width: u32,
    height: u32,
    head: u32,
    count: u32,
    initialized: u32,
    /// A status; the first failure stays until the next init.
    error: u32,
    held: u32,
    raw_flags: u32,
    frame_ready: u32,
    last_touch: Touch,
    sequence: u64,
    last_frame: u64,
    events: u64,
    coalesced_moves: u64,
    frames: u64,
    raw_calls: u64,
    down_edges: u64,
    up_edges: u64,
    resets: u64,
    overflows: u64,
}
const SIDES: std::ops::RangeInclusive<u32> = 1..=4096;
impl PointerInput {
    /// The finger is down, or an event waits.
    pub fn holds(&self) -> bool {
        self.held != 0 || self.count != 0
    }
    fn new(input: *mut Input, latest: Result<Touches>, width: u32, height: u32) -> Result<Self> {
        let sequence = match latest {
            /* another producer's fingers are not erased */
            Ok(s) if s.touch_count != 0 => return Err(Status::Unavailable),
            Ok(s) => s.sequence,
            Err(Status::Unavailable) => 0,
            Err(e) => return Err(e),
        };
        Ok(Self {
            queue: [Pointer { kind: 0, x: 0, y: 0 }; QUEUE],
            input,
            width,
            height,
            head: 0,
            count: 0,
            initialized: 1,
            error: 0,
            held: 0,
            raw_flags: 0,
            frame_ready: 0,
            last_touch: Touch::default(),
            sequence,
            last_frame: 0,
            events: 0,
            coalesced_moves: 0,
            frames: 0,
            raw_calls: 0,
            down_edges: 0,
            up_edges: 0,
            resets: 0,
            overflows: 0,
        })
    }
    fn valid(&self) -> bool {
        self.initialized == 1 && !self.input.is_null() && SIDES.contains(&self.width) && SIDES.contains(&self.height) && self.head < QUEUE as u32 && self.count <= QUEUE as u32
    }
    fn usable(&self) -> Result<()> {
        if self.valid() { Status::check(self.error) } else { Err(Status::Invalid) }
    }
    fn at(&self, n: u32) -> usize {
        (self.head + n) as usize % QUEUE
    }
    fn receive(&mut self, event: Option<&Pointer>) {
        if self.initialized == 0 || self.error != 0 {
            return;
        }
        let Some(event) = event.filter(|e| self.valid() && (POINTER_DOWN..=POINTER_RESET).contains(&e.kind)) else {
            self.error = Status::Invalid as u32;
            return;
        };
        if event.kind == POINTER_MOVE && self.count != 0 {
            let newest = self.at(self.count - 1);
            if self.queue[newest].kind == POINTER_MOVE {
                self.queue[newest] = *event;
                self.events += 1;
                self.coalesced_moves += 1;
                return;
            }
        }
        if self.count == QUEUE as u32 {
            self.overflows += 1;
            self.error = Status::Unavailable as u32;
            return;
        }
        let free = self.at(self.count);
        self.queue[free] = *event;
        self.count += 1;
        self.events += 1;
    }
    /// Takes the next event for a frame.
    fn take(&mut self) -> Result<()> {
        let held = self.held != 0;
        self.raw_flags = if held { TOUCHING } else { 0 };
        if self.count == 0 {
            return Ok(());
        }
        let event = self.queue[self.head as usize];
        self.head = self.at(1) as u32;
        self.count -= 1;
        match event.kind {
            POINTER_DOWN => {
                if !held {
                    self.raw_flags = JUST_TOUCHED;
                    self.down_edges += 1;
                }
                self.held = 1;
                self.last_touch = Touch { id: 1, active: 1, x: event.x, y: event.y };
            }
            POINTER_MOVE if held => (self.last_touch.x, self.last_touch.y) = (event.x, event.y),
            POINTER_MOVE => {}
            POINTER_UP | POINTER_RESET => {
                self.resets += u64::from(event.kind == POINTER_RESET);
                if held {
                    self.raw_flags = JUST_LEFT;
                    self.up_edges += 1;
                }
                self.held = 0;
            }
            _ => return Err(Status::Invalid),
        }
        Ok(())
    }
    /// The state after `frame`; `None` when that frame was already served.
    fn frame(&self, frame: u64, input: &mut Input) -> Result<Option<Self>> {
        if self.frame_ready != 0 && frame <= self.last_frame {
            return if frame == self.last_frame { Ok(None) } else { Err(Status::Invalid) };
        }
        let current = match input.get() {
            Ok(s) if !one_finger(&s) => return Err(Status::Unavailable),
            Err(Status::Unavailable) => Touches::default(),
            other => other?,
        };
        let sequence = current.sequence.max(self.sequence).checked_add(1).ok_or(Status::Unavailable)?;
        let mut next = *self;
        next.take()?;
        let mut feed = Touches::default();
        (feed.sequence, feed.buttons) = (sequence, current.buttons);
        if next.held != 0 {
            feed.touch_count = 1;
            feed.touches[0] = next.last_touch;
        }
        Status::check(input.feed(feed) as u32)?;
        next.sequence = sequence;
        next.last_frame = frame;
        next.frame_ready = 1;
        next.frames += 1;
        Ok(Some(next))
    }
    /// The game's touch count and its one entry: flags, id and the pixel, or nothing.
    fn raw(&self, input: &Input) -> Result<Option<[u32; 4]>> {
        if self.frame_ready == 0 {
            return Err(Status::Unavailable);
        }
        let now = input.get()?;
        if now.sequence != self.sequence || !one_finger(&now) || self.held != now.touch_count {
            return Err(Status::Unavailable);
        }
        let touch = if self.held != 0 { now.touches[0] } else { self.last_touch };
        let pixel = |at: u16, side: u32| (u32::from(at) * (side - 1) + 32767) / 65535;
        Ok((self.raw_flags != 0).then(|| [self.raw_flags, touch.id, pixel(touch.x, self.width), pixel(touch.y, self.height)]))
    }
}
/// No finger, or only the one of this bridge.
fn one_finger(s: &Touches) -> bool {
    s.touch_count == 0 || (s.touch_count == 1 && s.touches[0].id == 1)
}

/// Three sets of the game's 149 logical buttons: pressed now, released now, held.
const SETS_BYTES: usize = 0x48;
const SET_BYTES: usize = 0x18;
const LEVER_OFFSET: usize = 0x80;
/// The game's numbers for attack, dash, target, Noble Phantasm and camera, in the order of the actions.
const BUTTONS: [u8; 5] = [7, 4, 3, 8, 10];
fn gameplay(frame: &Frame) -> Result<([u8; SETS_BYTES], [i32; 2])> {
    let Frame { held, pressed, released, move_x, move_y, .. } = *frame;
    let level = -1.0..=1.0;
    if (held | pressed | released) >> BUTTONS.len() != 0 || pressed & !held != 0 || released & held != 0 || !level.contains(&move_x) || !level.contains(&move_y) {
        return Err(Status::Invalid);
    }
    let mut sets = [0; SETS_BYTES];
    for (set, actions) in sets.as_chunks_mut::<SET_BYTES>().0.iter_mut().zip([pressed, released, held]) {
        for (_, button) in BUTTONS.iter().enumerate().filter(|(action, _)| actions >> action & 1 != 0) {
            set[usize::from(button >> 3)] |= 1 << (button & 7);
        }
    }
    /* thousandths of a full push, to the nearest; its y grows towards the player */
    let thousandths = |v: f32| {
        let v = v * 1000.0;
        (if v < 0.0 { v - 0.5 } else { v + 0.5 }) as i32
    };
    Ok((sets, [thousandths(move_x), -thousandths(move_y)]))
}

pub mod ffi {
    use super::*;

    /// # Safety
    /// As the headers say for every function here: valid or null pointers, and callbacks that keep to their contract.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_mode_read(m: *const Memory, v: *mut ModeView) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (m.as_ref(), v.as_mut()) } {
            (Some(m), Some(v)) if m.read.is_some() => v.read(m).into(),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_mode_tail_due(v: *const ModeView) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { v.as_ref() }.is_some_and(ModeView::start_is_over).into()
    }
    /// # Safety
    /// See `fgo_portable_mode_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_options_validate(o: *const Options) -> Status {
        // SAFETY: the caller's promise.
        if unsafe { o.as_ref() }.is_some_and(Options::valid) { Status::Ok } else { Status::Invalid }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_tail_due(g: *const Guest, t: *const Tail, due: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        let (Some(g), Some(t), Some(due)) = (unsafe { (g.as_ref(), t.as_ref(), due.as_mut()) }) else { return Status::Invalid };
        *due = 0;
        tail_due(g, t.started != 0).map(|yes| *due = yes.into()).into()
    }
    /// # Safety
    /// See `fgo_portable_mode_read`. The game's code runs in here and may come back with the same `t`, so it is only
    /// touched between the calls.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_run_tail(g: *const Guest, o: *const Options, t: *mut Tail) -> Status {
        // SAFETY: the caller's promise.
        let (Some(g), Some(o)) = (unsafe { (g.as_ref(), o.as_ref()) }) else { return Status::Invalid };
        // SAFETY: checked for null first; no reference to `*t` is kept.
        unsafe {
            if t.is_null() || g.call.is_none() || g.memory.read.is_none() || g.memory.image(TITLE_SERVICE_FLAG + 1).is_err() || !o.valid() || (*t).started != 0 {
                return Status::Invalid;
            }
            match tail_due(g, false) {
                Ok(true) => {}
                Ok(false) => return Status::Unavailable,
                Err(e) => return e,
            }
            /* set before the first step: a failed or a nested one never starts them again */
            (*t).started = 1;
            (*t).executions += 1;
            for i in 0..STEPS {
                let step = i as u32 + 1;
                (*t).step = step;
                if i == CLOSING_TASK && o.start_closing_task == 0 {
                    g.note(step, SKIPPED);
                    continue;
                }
                (*t).calls[i] += 1;
                let at = (*t).order_count as usize;
                if at < STEPS {
                    (*t).order[at] = step;
                }
                (*t).order_count += 1;
                g.note(step, STARTED);
                if let Err(e) = tail_step(g, o, i) {
                    (*t).failed = 1;
                    g.note(step, FAILED);
                    return e;
                }
                (*t).steps_done += 1;
                g.note(step, DONE);
            }
            (*t).completed = 1;
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_portable_mode_read`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_capability_record_validate(r: *const Capabilities) -> Status {
        // SAFETY: the caller's promise.
        if unsafe { r.as_ref() }.is_some_and(Capabilities::valid) { Status::Ok } else { Status::Invalid }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`; `settings` is one byte.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_title_capability_record(settings: *const u8, out: *mut Capabilities) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (settings.as_ref(), out.as_mut()) } {
            (Some(&server), Some(out)) => Capabilities::of_title(server).map(|r| *out = r).into(),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`; `title` and `out` may be the same record.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_capability_record(title: *const Capabilities, product: *const Product, out: *mut Capabilities) -> Status {
        // SAFETY: the caller's promise; copied before anything is written.
        unsafe {
            let title = title.as_ref().copied().filter(Capabilities::valid);
            match title {
                Some(title) if !out.is_null() && product.as_ref() == Some(&PRODUCT) => out.write(title.restricted()),
                _ => return Status::Invalid,
            }
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_portable_mode_read`; the input service outlives `s`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_input_init(s: *mut PointerInput, input: *mut Input, width: u32, height: u32) -> Status {
        if s.is_null() || input.is_null() || !SIDES.contains(&width) || !SIDES.contains(&height) {
            return Status::Invalid;
        }
        // SAFETY: checked; `s` may hold anything before.
        unsafe { PointerInput::new(input, (*input).get(), width, height).map(|new| s.write(new)).into() }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`; `user` is an input of `fgo_portable_input_init`, or all zero.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_input_pointer_sink(user: *mut c_void, event: *const Pointer) {
        // SAFETY: the caller's promise.
        unsafe {
            if let Some(s) = user.cast::<PointerInput>().as_mut() {
                s.receive(event.as_ref());
            }
        }
    }
    /// # Safety
    /// See `fgo_portable_input_pointer_sink`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_input_frame(s: *mut PointerInput, frame: u64) -> Status {
        // SAFETY: the caller's promise; `usable` checks the service's pointer.
        unsafe {
            let Some(s) = s.as_mut() else { return Status::Invalid };
            let next = s.usable().and_then(|()| s.frame(frame, &mut *s.input));
            next.map(|next| *s = next.unwrap_or(*s)).into()
        }
    }
    /// # Safety
    /// See `fgo_portable_input_pointer_sink`; `bytes` bytes at `out`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_input_raw(s: *mut PointerInput, out: *mut c_void, bytes: u32) -> Status {
        // SAFETY: the caller's promise; the record is long enough for both places.
        unsafe {
            let Some(s) = s.as_mut().filter(|s| s.valid() && !out.is_null() && bytes >= RECORD_BYTES) else { return Status::Invalid };
            let entry = s.usable().and_then(|()| s.raw(&*s.input));
            entry
                .map(|entry| {
                    let out = out.cast::<u8>();
                    *out.add(0xa8) = entry.is_some().into();
                    out.add(0xac).cast::<[[u8; 4]; 4]>().write_unaligned(entry.unwrap_or_default().map(u32::to_le_bytes));
                    s.raw_calls += 1;
                })
                .into()
        }
    }
    /// # Safety
    /// See `fgo_portable_mode_read`; `bytes` bytes at `out`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_portable_input_gameplay(frame: *const Frame, out: *mut c_void, bytes: u32) -> Status {
        // SAFETY: the caller's promise; the record is long enough for both places.
        unsafe {
            let Some(frame) = frame.as_ref().filter(|_| !out.is_null() && bytes >= RECORD_BYTES) else { return Status::Invalid };
            gameplay(frame)
                .map(|(sets, lever)| {
                    let out = out.cast::<u8>();
                    out.cast::<[u8; SETS_BYTES]>().write_unaligned(sets);
                    out.add(LEVER_OFFSET).cast::<[[u8; 4]; 2]>().write_unaligned(lever.map(i32::to_le_bytes));
                })
                .into()
        }
    }
}
