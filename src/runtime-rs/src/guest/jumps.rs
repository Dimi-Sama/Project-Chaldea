//! `setjmp` and `longjmp` of the game (contract: `src/guest/boot/executor/guest_nlj.h`), on its own stack and registers.
//!
//! `setjmp` writes the 256 bytes that Microsoft's library would. `longjmp` cleans up the frames that it leaves, as Windows
//! does with `RtlUnwindEx` (not when the context has no frame), loads the registers, and lets the translated functions return
//! down to the one that called `setjmp`, like a C++ `catch` (`eh`). A jump that this cannot do exactly (over a `__finally`, a
//! function of the host, a `catch` block, a frame that has returned, with a changed buffer...) is refused before anything is
//! changed, and the host stops the game there.
//!
//! A context is good for as long as the call that made it: each thread keeps a list of them. Those whose stack pointer is
//! below the thread's have returned, and go at the next `setjmp` or `longjmp`; for the others the walk has to find the same
//! function, entered at the same place of the stack, from the same call.
use super::eh::{
    Dispatch, WalkFrame,
    image::{self, Classify, Function, Image},
    machine::{Cpu, Machine, RAX, RBP, RBX, RDI, RSI},
};
use std::{
    cell::Cell,
    ffi::{CStr, c_char, c_void},
    ptr::null_mut,
    sync::atomic::{AtomicPtr, Ordering},
};

const BUFFER: usize = 0x100;
/// The control word of the old floating-point unit when a thread starts: no translated code can change it.
const FLOAT_CONTROL: u16 = 0x27f;
const MAX_CONTEXTS: usize = 256;
const MAX_FRAMES: usize = 1024;

/* where things are in the buffer (`_JUMP_BUFFER`) */
const FRAME: u64 = 0x00;
const STACK: u64 = 0x10;
const PC: u64 = 0x50;
const MXCSR: u64 = 0x58;
const OLD_CONTROL: u64 = 0x5c;
/// Two bytes that nobody writes, and that are not compared.
const SPARE: std::ops::Range<usize> = 0x5e..0x60;
const VECTORS: u64 = 0x60;
const GENERAL: [(u64, usize); 8] = [(0x08, RBX), (0x18, RBP), (0x20, RSI), (0x28, RDI), (0x30, 12), (0x38, 13), (0x40, 14), (0x48, 15)];
fn vectors() -> impl Iterator<Item = (u64, usize)> {
    (0..10).map(|i| (VECTORS + 16 * i as u64, 6 + i))
}

/// `enum gnlj_status`: why a jump or a capture is refused.
#[derive(Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
enum Refusal {
    Buffer = 1,
    Caller,
    Capacity,
    Unknown,
    Modified,
    Stale,
    Boundary,
    Handler,
    Cookie,
    Metadata,
    Cleanup,
    OldControl,
}
const TEXTS: [&CStr; 13] = [
    c"ok",
    c"jump buffer is not 256 bytes of aligned, usable guest memory",
    c"setjmp caller cannot own a context (no unwind record, or Frame is not its establisher frame)",
    c"too many live jump contexts or guest frames",
    c"longjmp to a buffer with no live context on this thread",
    c"longjmp to a buffer modified since setjmp",
    c"longjmp to a context whose activation has returned",
    c"longjmp across a host adapter, catch block or cleanup",
    c"longjmp across a termination handler or an unknown language handler",
    c"longjmp across a frame with a broken stack cookie",
    c"longjmp across a frame with unusable unwind metadata",
    c"exception left a cleanup run by longjmp",
    c"longjmp buffer holds an x87 control word the translator cannot represent",
];

/* enum gnlj_event_kind */
const EV_CAPTURE: i32 = 0;
const EV_JUMP: i32 = 1;
const EV_CLEANUP: i32 = 2;
const EV_REJECT: i32 = 3;
/// `gnlj_event`
#[repr(C)]
pub struct Event {
    kind: i32,
    zero: i32,
    a: u64,
    b: u64,
    c: u64,
    n: i32,
    m: i32,
}
/// `gnlj_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    image_base: u64,
    handler_kind: Classify,
    span_ok: Option<unsafe extern "C" fn(*mut Cpu, u64, u64, i32) -> i32>,
    event: Option<unsafe extern "C" fn(*mut Cpu, *const Event)>,
}
/// `gnlj_stats`
#[repr(C)]
pub struct Stats {
    captures: Cell<u64>,
    recaptures: Cell<u64>,
    jumps: Cell<u64>,
    jumps_unwinding: Cell<u64>,
    frames_abandoned: Cell<u64>,
    cleanups: Cell<u64>,
    states_unwound: Cell<u64>,
    cookie_checks: Cell<u64>,
    pruned: Cell<u64>,
    rejected: [Cell<u64>; TEXTS.len()],
    live: Cell<u32>,
    max_live: Cell<u32>,
    max_frames: Cell<u32>,
    zero: u32,
}
fn count(n: &Cell<u64>) {
    n.update(|n| n + 1)
}

/// A context, and the call that made it.
#[derive(Clone, Copy)]
struct Context {
    buffer: u64,
    stack: u64,
    pc: u64,
    function: u32,
    /// The stack pointer when that function was entered, and where it returns to.
    entry: u64,
    returns_to: u64,
    bytes: [u8; BUFFER],
}
/// A frame that the jump goes through, and what there is to clean up in it: its function's tables and the state to stop at.
#[derive(Clone, Copy)]
struct Frame {
    function: u32,
    pc: u64,
    base: u64,
    caller_pc: u64,
    plan: Option<(Function, i32)>,
}
/// What belongs to one of the game's threads, in memory that the caller gives (all 0 at first). In cells: a cleanup is code of
/// the game, and may use contexts of its own.
pub struct Thread {
    contexts: [Cell<Context>; MAX_CONTEXTS],
    count: Cell<usize>,
    /// Each is written before it is read.
    frames: [Cell<std::mem::MaybeUninit<Frame>>; MAX_FRAMES],
    stats: Stats,
}

struct Program {
    host: Host,
    image: Image,
}
/// Set once, when the program starts.
static PROGRAM: AtomicPtr<Program> = AtomicPtr::new(null_mut());

/// One call of `setjmp` or `longjmp`.
struct Call {
    machine: Machine,
    eh: Dispatch,
    program: &'static Program,
    thread: &'static Thread,
    buffer: u64,
}
type Refused = (Refusal, u64);
impl Call {
    fn event(&self, kind: i32, [a, b, c]: [u64; 3], [n, m]: [i32; 2]) {
        if let Some(event) = self.program.host.event {
            // SAFETY: the host's function, with this thread's state.
            unsafe { event(self.machine.cpu(), &Event { kind, zero: 0, a, b, c, n, m }) }
        }
    }
    fn usable(&self, write: bool) -> Result<(), Refused> {
        let span_ok = |ok: unsafe extern "C" fn(*mut Cpu, u64, u64, i32) -> i32| {
            // SAFETY: the host's function, with this thread's state.
            unsafe { ok(self.machine.cpu(), self.buffer, BUFFER as u64, write.into()) != 0 }
        };
        let good = self.buffer != 0 && self.buffer & 15 == 0 && self.program.host.span_ok.is_none_or(span_ok);
        if good { Ok(()) } else { Err((Refusal::Buffer, self.buffer)) }
    }
    fn bytes(&self) -> [u8; BUFFER] {
        let mut bytes = [0; BUFFER];
        for (i, part) in bytes.as_chunks_mut::<16>().0.iter_mut().enumerate() {
            *part = self.machine.memory.get::<u128>(self.buffer + 16 * i as u64).to_ne_bytes();
        }
        bytes
    }
    fn contexts(&self) -> &'static [Cell<Context>] {
        &self.thread.contexts[..self.thread.count.get()]
    }
    fn find(&self) -> Option<&'static Cell<Context>> {
        self.contexts().iter().find(|c| c.get().buffer == self.buffer)
    }
    /// Drops the contexts of the calls that have returned.
    fn prune(&self) {
        let mut kept = 0;
        for c in self.contexts() {
            let context = c.get();
            if context.stack < self.machine.stack() {
                count(&self.thread.stats.pruned);
                continue;
            }
            self.thread.contexts[kept].set(context);
            kept += 1;
        }
        self.thread.count.set(kept);
        self.thread.stats.live.set(kept as u32);
    }

    fn capture(&self, frame: u64, pc: u64) -> Result<(), Refused> {
        let (m, t, buffer) = (self.machine, self.thread, self.buffer);
        self.usable(true)?;
        let mut owner = None;
        self.eh.walk(pc, |f| {
            owner = Some((f.function, f.base, f.caller_stack - 8, f.caller_pc));
            false
        });
        let Some((function, _, entry, returns_to)) = owner.filter(|(f, base, ..)| *f != 0 && (frame == 0 || frame == *base)) else {
            return Err((Refusal::Caller, pc));
        };
        self.prune();
        let place = match self.find() {
            Some(place) => {
                count(&t.stats.recaptures);
                place
            }
            None => {
                let n = t.count.get();
                let place = t.contexts.get(n).ok_or((Refusal::Capacity, n as u64))?;
                t.count.set(n + 1);
                place
            }
        };
        m.memory.set(buffer + FRAME, frame);
        m.memory.set(buffer + STACK, m.stack());
        m.memory.set(buffer + PC, pc);
        m.memory.set(buffer + MXCSR, m.float_control());
        m.memory.set(buffer + OLD_CONTROL, FLOAT_CONTROL);
        for (at, i) in GENERAL {
            m.memory.set(buffer + at, m.general(i));
        }
        for (at, i) in vectors() {
            m.memory.set(buffer + at, m.vector(i));
        }
        place.set(Context { buffer, stack: m.stack(), pc, function, entry, returns_to, bytes: self.bytes() });
        let live = t.count.get() as u32;
        count(&t.stats.captures);
        t.stats.live.set(live);
        t.stats.max_live.update(|n| n.max(live));
        self.event(EV_CAPTURE, [buffer, function.into(), pc], [live as i32, 0]);
        m.set_general(RAX, 0);
        Ok(())
    }

    fn frame(&self, i: usize) -> Frame {
        // SAFETY: `walk_to` wrote it: `i` is below the number that it gave.
        unsafe { self.thread.frames[i].get().assume_init() }
    }
    fn set_frame(&self, i: usize, f: Frame) {
        self.thread.frames[i].set(std::mem::MaybeUninit::new(f))
    }
    /// Writes down the frames from the call of `longjmp` to the context's own; gives how many.
    fn walk_to(&self, owner: &Context, pc: u64) -> Result<usize, Refused> {
        let (mut n, mut found, mut full) = (0, false, false);
        let mut last = None;
        self.eh.walk(pc, |f: &WalkFrame| {
            full = n == MAX_FRAMES;
            if full {
                return false;
            }
            let entry = f.caller_stack - 8;
            let (function, base) = (f.function, f.base);
            self.set_frame(n, Frame { function, pc: f.pc, base, caller_pc: f.caller_pc, plan: None });
            n += 1;
            last = Some((entry, function));
            found = entry == owner.entry && function == owner.function && f.caller_pc == owner.returns_to;
            entry < owner.entry
        });
        if full {
            return Err((Refusal::Capacity, n as u64));
        }
        if !found {
            // Past the owner's place without meeting it: it has returned. Before it: the frames end at the host.
            let passed = last.is_some_and(|(entry, _)| entry >= owner.entry);
            let refusal = if passed { Refusal::Stale } else { Refusal::Boundary };
            return Err((refusal, last.map_or(0, |(_, function)| function.into())));
        }
        // each of them was called by the game's code
        let image = &self.program.image;
        match (0..n - 1).map(|i| self.frame(i)).find(|f| image.rva(f.caller_pc) >= image.size) {
            Some(f) => Err((Refusal::Boundary, f.function.into())),
            None => Ok(n),
        }
    }
    /// What there is to clean up in a frame; `target` = where it goes on, if it is the last one. Changes nothing.
    fn plan(&self, f: &Frame, target: Option<u64>) -> Result<Option<(Function, i32)>, Refusal> {
        let (image, memory) = (&self.program.image, self.machine.memory);
        if f.function == 0 {
            return Ok(None);
        }
        let record = image.record_at(f.function).ok_or(Refusal::Metadata)?;
        let unwind = image.unwind(record);
        if unwind.version != 1 || unwind.flags & image::CHAINED != 0 {
            return Err(Refusal::Metadata); // a function's first record continues no other
        }
        if unwind.flags & image::HAS_UNWINDER == 0 {
            return Ok(None);
        }
        let (kind, mut data) = image.handler(&unwind);
        match kind {
            image::NONE => return Ok(None),
            image::SYSTEM => {
                // the `__try` blocks that the code is in: a `__finally` has nowhere to go on
                let target = target.map(|t| image.rva(t));
                for i in 0..u64::from(memory.get::<u32>(data)) {
                    let [begin, end, _, next] = [0, 4, 8, 12].map(|o| u64::from(memory.get::<u32>(data + 4 + 16 * i + o)));
                    if !(begin..end).contains(&image.rva(f.pc)) {
                        continue;
                    }
                    if target.is_some_and(|t| (begin..end).contains(&t)) {
                        break;
                    }
                    if next == 0 {
                        return Err(Refusal::Handler);
                    }
                    if target == Some(next) {
                        break;
                    }
                }
                return Ok(None);
            }
            image::COOKIE | image::COOKIE_CXX => {
                if kind == image::COOKIE_CXX {
                    data += 4;
                }
                count(&self.thread.stats.cookie_checks);
                if !image.cookie_intact(f.base, data) {
                    return Err(Refusal::Cookie);
                }
                if kind == image::COOKIE {
                    return Ok(None);
                }
                data -= 4;
            }
            image::CXX => {}
            _ => return Err(Refusal::Handler),
        }
        let function = image.function(image.base + u64::from(memory.get::<u32>(data))).ok_or(Refusal::Metadata)?;
        if function.states == 0 {
            return Ok(None);
        }
        let stop = target.map_or(-1, |pc| image.state_at(&function, pc));
        if stop < -1 || stop >= function.states {
            return Err(Refusal::Metadata);
        }
        // the states that the cleanup will go through
        let mut state = self.state(f, &function);
        let mut steps = 0;
        while state != -1 && state > stop {
            if state < 0 || state >= function.states || steps > function.states {
                return Err(Refusal::Metadata);
            }
            state = image.step(&function, state).0;
            steps += 1;
        }
        Ok(Some((function, stop)))
    }
    fn state(&self, f: &Frame, function: &Function) -> i32 {
        self.program.image.state_in(function, f.base.wrapping_add_signed(function.slot.into()), f.pc)
    }
    fn clean_up(&self, f: &Frame, function: &Function, stop: i32, pc: u64) -> Result<(), Refused> {
        let (image, memory, stats) = (&self.program.image, self.machine.memory, &self.thread.stats);
        let slot = f.base.wrapping_add_signed(function.slot.into());
        let mut state = self.state(f, function);
        while state != -1 && state > stop {
            let (next, action) = image.step(function, state);
            count(&stats.states_unwound);
            if action != 0 {
                memory.set(slot, next);
                count(&stats.cleanups);
                self.event(EV_CLEANUP, [f.function.into(), action.into(), 0], [state, next]);
                // below the frame that called `longjmp`: everything above is still as it was
                let code = image.base + u64::from(action);
                self.eh.run(pc, code, code, f.base).map_err(|()| (Refusal::Cleanup, f.function.into()))?;
            }
            state = next;
        }
        memory.set(slot, state);
        Ok(())
    }
    fn jump(&self, value: u32, pc: u64) -> Result<(), Refused> {
        let (m, t, buffer) = (self.machine, self.thread, self.buffer);
        self.usable(false)?;
        self.prune();
        let owner = self.find().ok_or((Refusal::Unknown, buffer))?.get();
        let control = m.memory.get::<u16>(buffer + OLD_CONTROL);
        if control != FLOAT_CONTROL {
            return Err((Refusal::OldControl, control.into()));
        }
        let bytes = self.bytes();
        if bytes[..SPARE.start] != owner.bytes[..SPARE.start] || bytes[SPARE.end..] != owner.bytes[SPARE.end..] {
            return Err((Refusal::Modified, buffer));
        }
        let n = self.walk_to(&owner, pc)?;
        t.stats.max_frames.update(|most| most.max(n as u32));
        if m.memory.get::<u64>(buffer + FRAME) != 0 {
            for i in 0..n {
                let f = self.frame(i);
                let plan = self.plan(&f, (i == n - 1).then_some(owner.pc)).map_err(|refusal| (refusal, f.function.into()))?;
                self.set_frame(i, Frame { plan, ..f });
            }
            count(&t.stats.jumps_unwinding);
            for i in 0..n {
                let f = self.frame(i);
                if let Some((function, stop)) = &f.plan {
                    self.clean_up(&f, function, *stop, pc)?;
                }
            }
        }
        m.set_stack(m.memory.get(buffer + STACK));
        m.set_float_control(m.memory.get(buffer + MXCSR));
        for (at, i) in GENERAL {
            m.set_general(i, m.memory.get(buffer + at));
        }
        for (at, i) in vectors() {
            m.set_vector(i, m.memory.get(buffer + at));
        }
        let value = value.max(1);
        m.set_general(RAX, value.into());
        m.set_program_counter(owner.pc);
        m.leave_to(owner.function, owner.entry, owner.pc);
        count(&t.stats.jumps);
        t.stats.frames_abandoned.update(|all| all + n as u64 - 1);
        self.event(EV_JUMP, [buffer, owner.function.into(), owner.pc], [n as i32 - 1, value as i32]);
        Ok(())
    }
    /// The status for the caller, and what was wrong.
    fn answer(&self, jump: bool, result: Result<(), Refused>) -> (i32, Option<u64>) {
        let Err((refusal, detail)) = result else { return (0, None) };
        count(&self.thread.stats.rejected[refusal as usize]);
        self.event(EV_REJECT, [self.buffer, detail, 0], [refusal as i32, jump.into()]);
        (refusal as i32, Some(detail))
    }
}

/// The C functions of `guest_nlj.h`.
///
/// # Safety
/// As the header says: `gnlj_init` after `geh_init`; `cpu` is that of the calling thread, and `thread` its storage.
mod ffi {
    use super::*;

    unsafe fn call(cpu: *mut Cpu, thread: *mut c_void, buffer: u64) -> Call {
        // SAFETY: see the module; the program is never freed, and a thread's storage goes after its last call.
        unsafe {
            let (program, thread) = (&*PROGRAM.load(Ordering::Acquire), &*thread.cast::<Thread>());
            Call { machine: Machine::new(cpu), eh: Dispatch::new(cpu), program, thread, buffer }
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gnlj_init(host: *const Host) {
        // SAFETY: see the module.
        let host = unsafe { *host };
        // SAFETY: the host's image and what it says of its handlers; the image stays as long as the program.
        let image = unsafe { Image::at(host.image_base, host.handler_kind) };
        PROGRAM.store(Box::leak(Box::new(Program { host, image })), Ordering::Release);
    }
    #[unsafe(no_mangle)]
    extern "C" fn gnlj_thread_bytes() -> u64 {
        size_of::<Thread>() as u64
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gnlj_thread_init(thread: *mut c_void) {
        // SAFETY: the storage has the size above; zeros are a thread without contexts.
        unsafe { thread.cast::<Thread>().write_bytes(0, 1) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gnlj_get_stats(thread: *const c_void) -> *const Stats {
        // SAFETY: a thread's storage.
        unsafe { &raw const (*thread.cast::<Thread>()).stats }
    }
    #[unsafe(no_mangle)]
    extern "C" fn gnlj_status_text(status: i32) -> *const c_char {
        usize::try_from(status).ok().and_then(|i| TEXTS.get(i)).unwrap_or(&c"?").as_ptr()
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gnlj_setjmp(cpu: *mut Cpu, thread: *mut c_void, buffer: u64, frame: u64, pc: u64) -> i32 {
        // SAFETY: see the module.
        let call = unsafe { call(cpu, thread, buffer) };
        call.answer(false, call.capture(frame, pc)).0
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn gnlj_longjmp(cpu: *mut Cpu, thread: *mut c_void, buffer: u64, value: u32, pc: u64, detail: *mut u64) -> i32 {
        // SAFETY: see the module.
        let call = unsafe { call(cpu, thread, buffer) };
        let (status, wrong) = call.answer(true, call.jump(value, pc));
        // SAFETY: null, or the caller's number.
        if let (Some(wrong), Some(to)) = (wrong, unsafe { detail.as_mut() }) {
            *to = wrong
        }
        status
    }
}
