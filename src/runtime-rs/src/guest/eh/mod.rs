//! The C++ exceptions of the game (contract: `src/guest/boot/executor/guest_eh.h`): what Windows and `__CxxFrameHandler3` do
//! for a `throw`, on the game's own stack and with the tables of its own program file.
//!
//! A `throw` looks for its handler frame by frame, and nothing is destroyed until there is one. Then the caught object is
//! made, the frames below the handler's are cleaned up from the youngest, and the `catch` block runs below everything that is
//! still in use: the exception lives in the frame that threw it, until its handler is done. Our own stack is not unwound:
//! `throw` returns with the thread "leaving", and the translated functions return one after the other down to the one that has
//! the handler, which goes on after its `catch` block (`eh_instr.h`).
//!
//! The game's code runs from here (cleanups, `catch` blocks, destructors, callbacks) and may throw in its turn, so what belongs
//! to a thread is in cells, and nothing here is held while it runs. The host may also leave a call of ours by a jump
//! (`longjmp`): no function on the way has anything to clean up, and its functions are plain `extern "C"` here. With `C-unwind`
//! and `panic = "abort"` the compiler puts a guard around each call that takes the jump of Windows for a panic.
pub(crate) mod image;
pub(crate) mod machine;
mod walk;

use image::{Function, Handler, Image, Try};
use machine::{Cpu, KEPT, KEPT_VECTORS, Machine, R8, R9, RAX, RCX, RDX};
use std::{
    cell::Cell,
    ffi::{CStr, c_char, c_void},
    ptr::null,
    sync::atomic::{AtomicPtr, Ordering},
};
use walk::{Broken, Context, Frame};

const MAX_CATCHES: usize = 64;
const MAX_EXCEPTIONS: usize = 64;
const MAX_CALLBACKS: usize = 32;

/* Return addresses that no code has: they tell a walk who called the frame. */
const MARK: u64 = 0x0ec0_de00_0000_0000;
/// + the number of the `catch` block that runs
const MARK_CATCH: u64 = MARK | 0x10_0000;
/// a cleanup, a destructor or a copy constructor
const MARK_CALL: u64 = MARK | 0x20_0000;
/// + the number of the callback: a function of the host called the game back
const MARK_HOST: u64 = MARK | 0x30_0000;
const MARK_NUMBER: u64 = 0xf_ffff;

/* enum geh_event_kind */
const EV_THROW: i32 = 0;
const EV_FRAME: i32 = 1;
const EV_COOKIE: i32 = 2;
const EV_TYPE_TEST: i32 = 3;
const EV_CATCH: i32 = 4;
const EV_CATCH_OBJECT: i32 = 5;
const EV_CLEANUP: i32 = 6;
const EV_BOUNDARY: i32 = 7;
const EV_DESTROY: i32 = 8;
const EV_CATCH_ENTER: i32 = 9;
const EV_CATCH_RETURN: i32 = 10;
const EV_RESUME: i32 = 11;
const EV_TERMINATE: i32 = 12;
const EV_ROOT_CATCH: i32 = 13;
const EV_HOST_FRAME: i32 = 14;

/// `geh_event`
#[repr(C)]
pub struct Event {
    kind: i32,
    zero: i32,
    a: u64,
    b: u64,
    c: u64,
    n: i32,
    m: i32,
    text: *const c_char,
}
/// `geh_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    image_base: u64,
    root_sentinel: u64,
    call: unsafe extern "C" fn(*mut Cpu, u64),
    handler_kind: image::Classify,
    event: Option<unsafe extern "C" fn(*mut Cpu, *const Event)>,
    terminate: unsafe extern "C" fn(*mut Cpu, *const c_char),
    fatal: unsafe extern "C" fn(*mut Cpu, *const c_char, u64),
}

macro_rules! counters { ($($(#[$note:meta])* $name:ident),*) => {
    /// `geh_stats`
    #[repr(C)]
    pub struct Stats { $($(#[$note])* $name: Cell<u64>),* }
} }
counters! {
    throws, rethrows, frames_searched, frames_unwound, type_tests, type_matches, catches, catch_all, typed_catches, cleanups,
    states_unwound, exceptions_destroyed, cookie_checks, catch_objects, funclet_frames_searched, boundaries_crossed, resumes,
    terminates, unwind_codes, slot_writes, chained_frames, base_class_matches, catch_by_reference, catch_bitwise,
    catch_by_copy, root_catches, host_callbacks, host_frames_crossed
}
fn count(n: &Cell<u64>) {
    n.update(|n| n + 1)
}

#[derive(Clone, Copy)]
struct Exception {
    object: u64,
    /// `ThrowInfo`
    info: u64,
    live: bool,
}
/// A `catch` block that runs.
#[derive(Clone, Copy)]
struct Catch {
    exception: usize,
    /// The frame that it belongs to: a walk goes on there.
    target: Context,
}
/// What the dispatch of one of the game's threads needs, in memory that the caller gives (all 0 at first).
pub struct Thread {
    exceptions: [Cell<Exception>; MAX_EXCEPTIONS],
    catches: [Cell<Catch>; MAX_CATCHES],
    running: Cell<usize>,
    /// The frame that called the host's function, for each function of the host that called the game back.
    callbacks: [Cell<Context>; MAX_CALLBACKS],
    depth: Cell<usize>,
    /// The host's caller of the outermost frame takes what the game does not.
    root_catch: Cell<bool>,
    /// The exception that it was given, and where its destructor may run.
    escaping: Cell<bool>,
    escaped: Cell<usize>,
    escaped_stack: Cell<u64>,
    stats: Stats,
}

struct Program {
    host: Host,
    image: Image,
}
/// Set once, when the program starts.
static PROGRAM: AtomicPtr<Program> = AtomicPtr::new(std::ptr::null_mut());

/// The handler that a search found.
#[derive(Clone, Copy)]
struct Found {
    depth: usize,
    try_index: u32,
    handler_index: u32,
    function: Function,
    base: u64,
    try_low: i32,
    handler: Handler,
    /// The type that it takes the exception as, and its place in the list of those that it may be taken as.
    catchable: u64,
    catchable_index: u32,
}
/// What called a frame.
enum Caller {
    Frame(Context),
    /// This runtime: a `catch` block, whose number and function's frame these are.
    Catch(usize, Context),
    /// This runtime: a cleanup, a destructor or a copy constructor.
    Call,
    /// A function of the host, whose number and caller these are.
    Host(usize, Context),
    Root,
}
/// The game's code did not return: it left for a frame further up.
struct Left;

/// One of the game's frames, for `Dispatch::walk`: `geh_walk_frame`.
#[repr(C)]
pub struct WalkFrame {
    pub function: u32,
    record: u32,
    chained: i32,
    zero: i32,
    pub pc: u64,
    pub base: u64,
    pub caller_pc: u64,
    pub caller_stack: u64,
    caller_general: [u64; 16],
}

/// The runtime for one call from a thread.
#[derive(Clone, Copy)]
pub(crate) struct Dispatch {
    machine: Machine,
    program: &'static Program,
    thread: &'static Thread,
}
impl Dispatch {
    /// # Safety
    /// `geh_init` and, on this thread, `geh_thread_init` were called; `cpu` is the state of this thread, where the game's code
    /// left it: its stack holds the frames that its tables tell.
    pub unsafe fn new(cpu: *mut Cpu) -> Self {
        // SAFETY: the caller's; the program is never freed, and the thread's part goes after the thread's last call.
        unsafe {
            let machine = Machine::new(cpu);
            Self { machine, program: &*PROGRAM.load(Ordering::Acquire), thread: &*machine.thread().cast() }
        }
    }
    fn image(&self) -> &'static Image {
        &self.program.image
    }
    fn stats(&self) -> &'static Stats {
        &self.thread.stats
    }
    fn at(&self, rva: u32) -> u64 {
        self.image().base + u64::from(rva)
    }
    fn event(&self, kind: i32, [a, b, c]: [u64; 3], [n, m]: [i32; 2], text: *const c_char) {
        if let Some(event) = self.program.host.event {
            let e = Event { kind, zero: 0, a, b, c, n, m, text: if text.is_null() { c"".as_ptr() } else { text } };
            // SAFETY: the host's function, with this thread's state.
            unsafe { event(self.machine.cpu(), &e) }
        }
    }
    /// Something that this runtime does not do, or tables that make no sense.
    fn fatal(&self, (what, detail): Broken) -> ! {
        // SAFETY: the host's function, with this thread's state. It does not return.
        unsafe { (self.program.host.fatal)(self.machine.cpu(), what.as_ptr(), detail) };
        std::process::abort()
    }
    /// `std::terminate`
    fn terminate(&self, short: &CStr, why: &CStr) -> ! {
        self.event(EV_TERMINATE, [0; 3], [0; 2], short.as_ptr());
        count(&self.stats().terminates);
        // SAFETY: see `fatal`.
        unsafe { (self.program.host.terminate)(self.machine.cpu(), why.as_ptr()) };
        std::process::abort()
    }

    fn frame(&self, c: &Context) -> Frame {
        Frame::at(self.image(), c, &self.stats().unwind_codes).unwrap_or_else(|broken| self.fatal(broken))
    }
    fn caller(&self, f: &Frame) -> Caller {
        let (pc, root) = (f.caller.pc, self.program.host.root_sentinel);
        let number = (pc & MARK_NUMBER) as usize;
        match pc & !MARK_NUMBER {
            _ if pc == root => Caller::Root,
            MARK_CATCH => Caller::Catch(number, self.thread.catches[number].get().target),
            MARK_CALL => Caller::Call,
            MARK_HOST => {
                let mut next = self.thread.callbacks[number].get();
                // The host's function was itself called with none of the game's frames in between: a callback that is only a
                // jump to an imported function (a table of methods with one of those in it).
                while next.pc & !MARK_NUMBER == MARK_HOST {
                    next = self.thread.callbacks[(next.pc & MARK_NUMBER) as usize].get();
                }
                if next.pc == root { Caller::Root } else { Caller::Host(number, next) }
            }
            _ => Caller::Frame(f.caller),
        }
    }
    /// The frames from the one that goes on at `pc`, until `each` says no or the host is reached; gives how many.
    pub fn walk(&self, pc: u64, mut each: impl FnMut(&WalkFrame) -> bool) -> i32 {
        // what this runtime called (a destructor that is only a jump to an imported function): no frame
        if pc == self.program.host.root_sentinel || matches!(pc & !MARK_NUMBER, MARK_CATCH | MARK_CALL | MARK_HOST) {
            return 0;
        }
        let mut c = Context::now(self.machine, pc);
        let mut n = 0;
        loop {
            let f = self.frame(&c);
            n += 1;
            let seen = WalkFrame {
                function: f.function,
                record: f.record,
                chained: f.chained.into(),
                zero: 0,
                pc: c.pc,
                base: f.base,
                caller_pc: f.caller.pc,
                caller_stack: f.caller.stack,
                caller_general: f.caller.general,
            };
            if !each(&seen) {
                return n;
            }
            match self.caller(&f) {
                Caller::Frame(next) | Caller::Host(_, next) => c = next,
                _ => return n,
            }
        }
    }

    fn function(&self, f: &Frame) -> Function {
        let at = self.at(self.image().memory.get(f.data));
        self.image().function(at).unwrap_or_else(|| self.fatal((c"language data is not an FH3 FuncInfo", at)))
    }
    /// The `try` block whose handlers `state` is in.
    fn catching(&self, fi: &Function, state: i32) -> Option<Try> {
        self.image().try_blocks(fi).rev().find(|t| t.catches_in(state))
    }
    /// The frame of the function: a `catch` block has its own, and in it the address of its function's.
    fn function_frame(&self, fi: &Function, f: &Frame, state: i32) -> u64 {
        for t in self.image().try_blocks(fi).rev().filter(|t| t.catches_in(state)) {
            if let Some(h) = (0..t.handlers).map(|i| self.image().catch_block(&t, i)).find(|h| h.code == f.function) {
                return self.image().memory.get(f.base + u64::from(h.frame));
            }
        }
        f.base
    }
    /// The decorated name of a type; 0 has none.
    fn name(&self, kind: u32) -> *const c_char {
        if kind == 0 { null() } else { (self.at(kind) + 16) as *const c_char }
    }
    /// Whether the handler takes everything: `catch (...)`.
    fn takes_all(&self, kind: u32) -> bool {
        kind == 0 || self.image().memory.get::<u8>(self.name(kind) as u64) == 0
    }
    /// Whether the handler takes a `ThrowInfo` with these attributes as this `CatchableType`: `__TypeMatch`.
    fn matches(&self, h: &Handler, catchable: u64, thrown: u32) -> bool {
        if self.takes_all(h.kind) {
            return true;
        }
        let memory = self.image().memory;
        let (properties, kind): (u32, u32) = (memory.get(catchable), memory.get(catchable + 4));
        if h.adjectives & 0x80 != 0 && properties & 0x10 != 0 {
            return true; // std::bad_alloc, as older compilers wrote it
        }
        let name = |kind: u32| memory.text(self.at(kind) + 16);
        // only by reference, const, unaligned, volatile: the handler has it if the type does
        let asks = [(properties & 2, 8), (thrown & 1, 1), (thrown & 4, 4), (thrown & 2, 2)];
        (h.kind == kind || name(h.kind).eq(name(kind))) && asks.iter().all(|(asked, has)| *asked == 0 || h.adjectives & has != 0)
    }
    fn check_cookie(&self, f: &Frame) {
        let data = match f.handler {
            image::COOKIE => f.data,
            image::COOKIE_CXX => f.data + 4,
            _ => return,
        };
        let intact = self.image().cookie_intact(f.base, data);
        count(&self.stats().cookie_checks);
        self.event(EV_COOKIE, [f.function.into(), 0, 0], [intact.into(), 0], null());
        if !intact {
            self.fatal((c"stack cookie of a frame is not intact (frame base or metadata wrong)", f.function.into()))
        }
    }
    fn is_cxx(f: &Frame) -> bool {
        matches!(f.handler, image::CXX | image::COOKIE_CXX)
    }
    fn catchables(&self, info: u64) -> (u32, u64) {
        let list = self.at(self.image().memory.get(info + 12));
        (self.image().memory.get(list), list + 4)
    }
    /// The name of the type at `i` in the list of those that an exception may be caught as.
    fn thrown_name(&self, info: u64, i: u32) -> *const c_char {
        let memory = self.image().memory;
        let catchable = self.at(memory.get(self.catchables(info).1 + 4 * u64::from(i)));
        (self.at(memory.get(catchable + 4)) + 16) as *const c_char
    }

    /// The handler for `e` in a frame of C++ code; also the state that the code is in and the one that the search used.
    fn search(&self, e: &Exception, f: &Frame) -> (Option<Found>, i32, i32) {
        let (image, stats) = (self.image(), self.stats());
        let fi = self.function(f);
        let state = image.state_at(&fi, f.here.pc);
        if fi.allowed_types != 0 {
            self.fatal((c"dynamic exception specification list is not supported", fi.at))
        }
        let noexcept = || {
            if fi.flags & 4 != 0 {
                self.terminate(c"noexcept", c"exception left a noexcept function")
            }
        };
        if fi.tries == 0 {
            noexcept();
            return (None, state, state);
        }
        let base = self.function_frame(&fi, f, state);
        if base != f.base {
            count(&stats.funclet_frames_searched);
        }
        // The frame remembers how far its searches came: what is thrown inside one of its `catch` blocks is not for the `try`
        // block of that one again.
        let slot = base.wrapping_add_signed(fi.slot.into());
        let mark = image.memory.get::<i32>(slot + 4);
        if state > mark {
            image.memory.set(slot, state);
            image.memory.set(slot + 4, state);
            stats.slot_writes.update(|n| n + 2);
        }
        let used = state.max(mark);
        // inside a `catch` block, only the `try` blocks in it count
        let around = self.catching(&fi, state);
        let thrown = image.memory.get(e.info);
        let (types, list) = self.catchables(e.info);
        for (i, t) in image.try_blocks(&fi).enumerate() {
            let outside = around.is_some_and(|a| t.low <= a.high || t.high > a.catch_high);
            if outside || !(t.low..=t.high).contains(&used) {
                continue;
            }
            for k in 0..t.handlers {
                let handler = image.catch_block(&t, k);
                for c in 0..types {
                    let catchable = self.at(image.memory.get(list + 4 * u64::from(c)));
                    let matches = self.matches(&handler, catchable, thrown);
                    count(&stats.type_tests);
                    let wanted = if handler.kind == 0 { 0 } else { self.at(handler.kind) };
                    let kind = self.at(image.memory.get(catchable + 4));
                    self.event(EV_TYPE_TEST, [wanted, kind, 0], [matches.into(), 0], self.name(handler.kind));
                    if matches {
                        count(&stats.type_matches);
                        let (try_index, handler_index, try_low) = (i as u32, k, t.low);
                        let (depth, function, catchable_index) = (0, fi, c);
                        let found = Found { depth, try_index, handler_index, function, base, try_low, handler, catchable, catchable_index };
                        return (Some(found), state, used);
                    }
                }
            }
        }
        // A `catch` block's frame is only a part of the function: the verdict falls at the function's own.
        if base == f.base {
            noexcept();
        }
        (None, state, used)
    }

    /// Calls the game's code below `stack`; gives what it returned.
    fn call(&self, at: u64, arguments: [u64; 3], stack: u64, mark: u64) -> Result<u64, Left> {
        let m = self.machine;
        let stack = stack - 8;
        m.memory.set(stack, mark);
        m.set_stack(stack);
        for (register, value) in [RCX, RDX, R8].into_iter().zip(arguments) {
            m.set_general(register, value);
        }
        // SAFETY: the host's function, for code of the game, with this thread's state.
        unsafe { (self.program.host.call)(m.cpu(), at) };
        if m.leaving() {
            return Err(Left);
        }
        if m.stack() != stack + 8 {
            self.fatal((c"guest routine called by the exception runtime returned with a wrong stack pointer", at))
        }
        Ok(m.general(RAX))
    }
    /// The part of an object that is of the type it is taken as: `__AdjustPointer`.
    fn adjust(&self, at: u64, catchable: u64) -> u64 {
        let memory = self.image().memory;
        let [member, table, within] = [8, 12, 16].map(|i| i64::from(memory.get::<i32>(catchable + i)));
        let mut to = at.wrapping_add_signed(member);
        if table >= 0 {
            let offsets = memory.get::<u64>(at.wrapping_add_signed(table));
            to = to.wrapping_add_signed(i64::from(memory.get::<i32>(offsets.wrapping_add_signed(within))) + table);
        }
        to
    }
    fn destroy(&self, exception: usize, stack: u64) {
        let cell = &self.thread.exceptions[exception];
        let e = cell.get();
        let destructor = self.image().memory.get::<u32>(e.info + 4);
        cell.set(Exception { live: false, ..e });
        count(&self.stats().exceptions_destroyed);
        self.event(EV_DESTROY, [e.object, destructor.into(), 0], [0; 2], self.thrown_name(e.info, 0));
        if destructor != 0 && self.call(self.at(destructor), [e.object, 0, 0], stack, MARK_CALL).is_err() {
            self.fatal((c"exception left an exception object's destructor", destructor.into()))
        }
    }
    /// Whether a `catch` block that runs is for this exception.
    fn in_use(&self, exception: usize) -> bool {
        self.thread.catches[..self.thread.running.get()].iter().any(|c| c.get().exception == exception)
    }
    /// The object that the handler asked for: `__BuildCatchObject`.
    fn make_object(&self, e: &Exception, found: &Found, stack: u64) {
        let (h, catchable, memory) = (&found.handler, found.catchable, self.image().memory);
        if self.takes_all(h.kind) || h.object == 0 {
            return;
        }
        let to = found.base.wrapping_add_signed(h.object.into());
        let [properties, size, copy] = [0, 20, 24].map(|i| memory.get::<u32>(catchable + i));
        let stats = self.stats();
        count(&stats.catch_objects);
        if h.adjectives & 8 != 0 {
            let object = self.adjust(e.object, catchable);
            memory.set(to, object);
            count(&stats.catch_by_reference);
            self.event(EV_CATCH_OBJECT, [to, object, 0], [0; 2], null());
        } else if properties & 1 != 0 || copy == 0 {
            if properties & 1 != 0 {
                memory.copy(to, e.object, size as usize);
                let pointer = if size == 8 { memory.get(to) } else { 0 };
                if pointer != 0 {
                    memory.set(to, self.adjust(pointer, catchable));
                }
            } else {
                memory.copy(to, self.adjust(e.object, catchable), size as usize);
            }
            count(&stats.catch_bitwise);
            self.event(EV_CATCH_OBJECT, [to, size.into(), 0], [1, 0], null());
        } else {
            count(&stats.catch_by_copy);
            self.event(EV_CATCH_OBJECT, [to, copy.into(), 0], [2, 0], null());
            // the third argument: make the virtual bases too
            let arguments = [to, self.adjust(e.object, catchable), u64::from(properties & 4 != 0)];
            if self.call(self.at(copy), arguments, stack, MARK_CALL).is_err() {
                self.fatal((c"exception left a catch object's copy constructor", copy.into()))
            }
        }
    }
    /// Runs the cleanups of a frame, from the state that it is in down to `target`: `__FrameUnwindToState`.
    fn clean_up(&self, f: &Frame, base: u64, fi: &Function, target: i32, stack: u64) {
        let (image, stats) = (self.image(), self.stats());
        let slot = base.wrapping_add_signed(fi.slot.into());
        let mut state = image.state_in(fi, slot, f.here.pc);
        while state != -1 && state > target {
            if state < 0 || state >= fi.states {
                self.fatal((c"unwind state outside the unwind map", fi.at))
            }
            let (next, action) = image.step(fi, state);
            count(&stats.states_unwound);
            if action != 0 {
                image.memory.set(slot, next);
                count(&stats.slot_writes);
                count(&stats.cleanups);
                self.event(EV_CLEANUP, [image.beginning(fi).into(), action.into(), 0], [state, next], null());
                if self.call(self.at(action), [self.at(action), base, 0], stack, MARK_CALL).is_err() {
                    self.fatal((c"exception left a cleanup funclet", action.into()))
                }
            }
            state = next;
        }
        image.memory.set(slot, state);
        count(&stats.slot_writes);
    }
    /// All of them; a `catch` block's frame only has its own, the others are its function's.
    fn clean_up_all(&self, f: &Frame, fi: &Function, stack: u64) {
        let state = self.image().state_at(fi, f.here.pc);
        let target = self.catching(fi, state).map_or(-1, |t| t.high);
        self.clean_up(f, self.function_frame(fi, f, state), fi, target, stack);
    }
    fn restore(&self, c: &Context) {
        for i in KEPT {
            self.machine.set_general(i, c.general[i]);
        }
        for i in KEPT_VECTORS {
            self.machine.set_vector(i, c.vector[i]);
        }
    }

    fn start(&self, object: u64, info: u64, pc: u64) -> usize {
        let t = self.thread;
        let rethrow = object == 0 && info == 0;
        count(&t.stats.throws);
        let exception = if rethrow {
            count(&t.stats.rethrows);
            match t.running.get() {
                0 => self.terminate(c"rethrow", c"rethrow without an exception being handled"),
                n => t.catches[n - 1].get().exception,
            }
        } else {
            let Some(free) = t.exceptions.iter().position(|e| !e.get().live) else { self.fatal((c"too many live exceptions", MAX_EXCEPTIONS as u64)) };
            t.exceptions[free].set(Exception { object, info, live: true });
            free
        };
        let e = t.exceptions[exception].get();
        if e.info == 0 {
            self.fatal((c"throw without ThrowInfo", pc))
        }
        self.event(EV_THROW, [e.object, e.info, pc], [rethrow.into(), 0], self.thrown_name(e.info, 0));
        exception
    }
    /// The frame that takes `e` (`Err`: the host does), counted from the youngest. Nothing changes but the frames' marks.
    fn find(&self, e: &Exception, from: &Context) -> Result<Found, usize> {
        let mut c = *from;
        let mut depth = 0;
        loop {
            let f = self.frame(&c);
            count(&self.stats().frames_searched);
            self.stats().chained_frames.update(|n| n + u64::from(f.chained));
            let (mut found, mut state, mut used) = (None, -2, -2);
            if f.flags & image::HAS_HANDLER != 0 {
                self.check_cookie(&f);
                match f.handler {
                    image::CXX | image::COOKIE_CXX => (found, state, used) = self.search(e, &f),
                    image::SYSTEM => self.fatal((c"structured exception handling frame in the path of a C++ exception", f.function.into())),
                    image::NONE | image::COOKIE => {}
                    _ => self.fatal((c"unknown language-specific handler", f.function.into())),
                }
            }
            let place = [f.function.into(), self.image().rva(c.pc), i64::from(state) as u64];
            self.event(EV_FRAME, place, [used, f.handler], null());
            if let Some(found) = found {
                return Ok(Found { depth, ..found });
            }
            c = match self.caller(&f) {
                Caller::Frame(next) | Caller::Catch(_, next) => next,
                Caller::Host(_, next) => {
                    count(&self.stats().host_frames_crossed);
                    next
                }
                Caller::Root if self.thread.root_catch.get() => return Err(depth),
                Caller::Root => self.terminate(c"unhandled", c"no handler for a thrown C++ exception"),
                Caller::Call => self.terminate(c"in-cleanup", c"exception left a cleanup, destructor or copy constructor during exception handling"),
            };
            depth += 1;
        }
    }
    /// Cleans up the frames from the youngest to the handler's, or all of them; gives the last one.
    fn unwind(&self, exception: usize, found: Option<&Found>, from: &Context, stack: u64) -> Frame {
        let t = self.thread;
        let mut c = *from;
        let mut depth = 0;
        loop {
            let f = self.frame(&c);
            count(&t.stats.frames_unwound);
            t.stats.chained_frames.update(|n| n + u64::from(f.chained));
            let last = found.filter(|found| found.depth == depth);
            if f.flags & image::HAS_UNWINDER != 0 {
                self.check_cookie(&f);
                if Self::is_cxx(&f) {
                    let fi = self.function(&f);
                    match last {
                        _ if fi.states == 0 => {}
                        Some(found) => self.clean_up(&f, found.base, &fi, found.try_low, stack),
                        None => self.clean_up_all(&f, &fi, stack),
                    }
                }
            }
            if last.is_some() {
                return f;
            }
            c = match self.caller(&f) {
                Caller::Frame(next) => next,
                // the host's function returns when it sees that the thread is leaving
                Caller::Host(number, next) => {
                    t.depth.set(number);
                    self.event(EV_HOST_FRAME, [f.function.into(), number as u64, 0], [0; 2], null());
                    next
                }
                Caller::Root if found.is_none() => return f,
                // out of a `catch` block that was still running: its exception ends, unless it is the one that flies
                Caller::Catch(number, next) => {
                    let left = t.catches[number].get().exception;
                    if number + 1 != t.running.get() {
                        self.fatal((c"catch blocks left out of order", number as u64))
                    }
                    t.running.set(number);
                    let ends = left != exception && t.exceptions[left].get().live && !self.in_use(left);
                    count(&t.stats.boundaries_crossed);
                    self.event(EV_BOUNDARY, [0; 3], [ends.into(), 0], null());
                    if ends {
                        self.destroy(left, stack);
                    }
                    next
                }
                _ => self.fatal((c"cleanup phase walked past the frame found by the search phase", f.function.into())),
            };
            depth += 1;
        }
    }
    /// `_CxxThrowException`, or `throw;` when both are 0. `floor`: the lowest address of the stack in use, 0 = where it is.
    pub fn throw(&self, object: u64, info: u64, pc: u64, floor: u64) {
        let (m, t, stats) = (self.machine, self.thread, self.stats());
        let exception = self.start(object, info, pc);
        let e = t.exceptions[exception].get();
        let from = Context::now(m, pc);
        let floor = if floor == 0 { from.stack } else { floor.min(from.stack) };
        let stack = (floor - 0x100) & !15; // the game's handlers run below everything in use

        let found = match self.find(&e, &from) {
            Ok(found) => found,
            Err(depth) => {
                count(&stats.root_catches);
                self.event(EV_ROOT_CATCH, [e.object, e.info, 0], [depth as i32 + 1, 0], null());
                let f = self.unwind(exception, None, &from, stack);
                t.escaping.set(true);
                t.escaped.set(exception);
                t.escaped_stack.set(stack);
                t.depth.set(0);
                self.restore(&f.caller);
                m.set_stack(f.caller.stack);
                m.leave_to(0, 0, 0);
                return;
            }
        };
        let (h, function) = (&found.handler, self.image().beginning(&found.function).into());
        let indices = [found.try_index as i32, found.handler_index as i32];
        count(&stats.catches);
        if self.takes_all(h.kind) {
            count(&stats.catch_all);
        } else {
            count(&stats.typed_catches);
            stats.base_class_matches.update(|n| n + u64::from(found.catchable_index > 0));
        }
        let object = if h.kind != 0 && h.object != 0 { found.base.wrapping_add_signed(h.object.into()) } else { 0 };
        self.event(EV_CATCH, [function, h.code.into(), object], indices, self.name(h.kind));
        self.make_object(&e, &found, stack);

        let f = self.unwind(exception, Some(&found), &from, stack);

        let number = t.running.get();
        if number >= MAX_CATCHES {
            self.fatal((c"too many nested catch blocks", MAX_CATCHES as u64))
        }
        t.running.set(number + 1);
        t.catches[number].set(Catch { exception, target: f.here });
        self.restore(&f.here);
        self.event(EV_CATCH_ENTER, [function, h.code.into(), 0], indices, null());
        let code = self.at(h.code);
        let Ok(next) = self.call(code, [code, found.base, 0], stack, MARK_CATCH | number as u64) else { return };
        self.event(EV_CATCH_RETURN, [next, h.code.into(), 0], [0; 2], null());
        if number + 1 != t.running.get() {
            self.fatal((c"catch block bookkeeping out of order", number as u64))
        }
        t.running.set(number);
        if !self.in_use(exception) {
            self.destroy(exception, stack);
        }
        // the state is that of the code again, and no search has marked it
        m.memory.set(found.base.wrapping_add_signed(found.function.slot.into()), -2i64 as u64);
        count(&stats.slot_writes);

        self.restore(&f.here);
        m.set_stack(f.here.stack);
        m.set_general(RAX, next);
        m.set_program_counter(next);
        m.leave_to(f.function, f.caller.stack - 8, next);
        count(&stats.resumes);
        self.event(EV_RESUME, [f.function.into(), next, f.here.stack], [0; 2], null());
    }

    /// A function of the host calls the game back: it stands where a frame of the imported function would be, and what it calls
    /// runs below its own caller. The fifth argument and those after it go on the stack. `Err`: return at once.
    fn callback(&self, pc: u64, at: u64, arguments: &[u64]) -> Result<u64, ()> {
        let (m, t) = (self.machine, self.thread);
        let number = t.depth.get();
        if number >= MAX_CALLBACKS {
            self.fatal((c"too many nested host callbacks", MAX_CALLBACKS as u64))
        }
        t.depth.set(number + 1);
        let from = Context::now(m, pc);
        t.callbacks[number].set(from);
        let stack = ((from.stack - 0x200) & !15) - 8;
        m.memory.set(stack, MARK_HOST | number as u64);
        for (i, value) in arguments.iter().enumerate().take(40).skip(4) {
            m.memory.set(stack + 8 + 8 * i as u64, *value);
        }
        m.set_stack(stack);
        for (i, register) in [RCX, RDX, R8, R9].into_iter().enumerate() {
            m.set_general(register, arguments.get(i).copied().unwrap_or(0));
        }
        count(&t.stats.host_callbacks);
        // SAFETY: see `call`.
        unsafe { (self.program.host.call)(m.cpu(), at) };
        if m.leaving() {
            return Err(());
        }
        if m.stack() != stack + 8 {
            self.fatal((c"guest callback returned to its host adapter with a wrong stack pointer", at))
        }
        if KEPT.iter().any(|i| m.general(*i) != from.general[*i]) {
            self.fatal((c"guest callback did not preserve a nonvolatile register", at))
        }
        m.set_stack(from.stack);
        t.depth.set(number);
        Ok(m.general(RAX))
    }
    /// A callback whose answer does not matter.
    pub fn run(&self, pc: u64, at: u64, first: u64, second: u64) -> Result<(), ()> {
        self.callback(pc, at, &[first, second]).map(|_| ())
    }
    fn end_escaped(&self) {
        let (m, t) = (self.machine, self.thread);
        if !t.escaping.replace(false) {
            return;
        }
        let stack = m.stack();
        m.set_leaving(false);
        if t.exceptions[t.escaped.get()].get().live {
            self.destroy(t.escaped.get(), t.escaped_stack.get());
        }
        m.set_stack(stack);
    }
}

/// The C functions of `guest_eh.h`.
///
/// # Safety
/// As the header says: `geh_init` first, then `geh_thread_init` on each thread; `cpu` is that of the calling thread, where the
/// game's code left it, and the pointers for results are valid or, where the header allows it, null.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_init(host: *const Host) {
        // SAFETY: see the module.
        let host = unsafe { *host };
        // SAFETY: the host's image and what it says of its handlers; the image stays as long as the program.
        let image = unsafe { Image::at(host.image_base, host.handler_kind) };
        PROGRAM.store(Box::leak(Box::new(Program { host, image })), Ordering::Release);
    }
    #[unsafe(no_mangle)]
    extern "C" fn geh_thread_bytes() -> u64 {
        size_of::<Thread>() as u64
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_thread_init(cpu: *mut Cpu, storage: *mut c_void) {
        // SAFETY: see the module; the storage has the size above, and zeros are a thread that has done nothing.
        unsafe {
            storage.cast::<Thread>().write_bytes(0, 1);
            let m = Machine::new(cpu);
            m.set_thread(storage);
            m.set_leaving(false);
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_reset(cpu: *mut Cpu) {
        // SAFETY: see the module.
        let d = unsafe { Dispatch::new(cpu) };
        d.thread.running.set(0);
        d.thread.depth.set(0);
        d.thread.escaping.set(false);
        for e in &d.thread.exceptions {
            e.set(Exception { live: false, ..e.get() });
        }
        d.machine.set_leaving(false);
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_get_stats(cpu: *mut Cpu) -> *const Stats {
        // SAFETY: see the module.
        unsafe { Dispatch::new(cpu) }.stats()
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_set_root_catch(cpu: *mut Cpu, on: i32) {
        // SAFETY: see the module.
        unsafe { Dispatch::new(cpu) }.thread.root_catch.set(on != 0)
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_escaped(cpu: *mut Cpu, object: *mut u64, info: *mut u64) -> i32 {
        // SAFETY: see the module.
        unsafe {
            let t = Dispatch::new(cpu).thread;
            if !t.escaping.get() {
                return 0;
            }
            let e = t.exceptions[t.escaped.get()].get();
            if let Some(to) = object.as_mut() {
                *to = e.object
            }
            if let Some(to) = info.as_mut() {
                *to = e.info
            }
        }
        1
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_exception_type(info: u64, index: i32) -> *const c_char {
        // SAFETY: see the module.
        let image = unsafe { &(*PROGRAM.load(Ordering::Acquire)).image };
        let list = image.base + u64::from(image.memory.get::<u32>(info + 12));
        if index < 0 || index >= image.memory.get(list) {
            return null();
        }
        let catchable = image.memory.get::<u32>(list + 4 + 4 * index as u64);
        (image.base + u64::from(image.word(catchable + 4)) + 16) as *const c_char
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_escaped_destroy(cpu: *mut Cpu) {
        // SAFETY: see the module.
        unsafe { Dispatch::new(cpu) }.end_escaped()
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_callback(cpu: *mut Cpu, pc: u64, at: u64, a: u64, b: u64, c: u64, d: u64, result: *mut u64) -> i32 {
        // SAFETY: see the module.
        unsafe { geh_callback_n(cpu, pc, at, [a, b, c, d].as_ptr(), 4, result) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_callback_n(cpu: *mut Cpu, pc: u64, at: u64, a: *const u64, count: i32, result: *mut u64) -> i32 {
        // SAFETY: see the module; there are `count` arguments.
        unsafe {
            let arguments = if count > 0 { std::slice::from_raw_parts(a, count as usize) } else { &[] };
            let Ok(value) = Dispatch::new(cpu).callback(pc, at, arguments) else { return 1 };
            if let Some(to) = result.as_mut() {
                *to = value
            }
        }
        0
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_throw(cpu: *mut Cpu, object: u64, info: u64, pc: u64, floor: u64) {
        // SAFETY: see the module.
        unsafe { Dispatch::new(cpu) }.throw(object, info, pc, floor)
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn geh_walk(cpu: *mut Cpu, pc: u64, each: unsafe extern "C" fn(*const WalkFrame, *mut c_void) -> i32, user: *mut c_void) -> i32 {
        // SAFETY: see the module; `each` gets the caller's own pointer back.
        unsafe { Dispatch::new(cpu) }.walk(pc, |f| unsafe { each(f, user) } != 0)
    }
}
