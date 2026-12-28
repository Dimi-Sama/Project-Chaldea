//! The game's renderer commands executed on their own thread (`FGO_VK_ASYNC_STREAM=1`; `vk_async.h` is the C++ version).
//!
//! The game's main thread would spend most of a battle's frame translating its renderer commands while its own work waits.
//! Here a command whose result the game does not use is copied into a ring with every byte of memory it reads, and a
//! thread executes the copies in order. Everything else stays synchronous.
//!
//! One rule: the device is used by one thread at a time. The game's thread enters it only through functions that first
//! `drain` the queue; the stream's thread uses it only while commands are queued. The positions in the ring order the
//! memory of the two threads.
//!
//! Which commands are queued is a closed list (`kind`): those without a result whose arguments are values, and the few
//! whose pointers have a known extent; those bytes are copied at once, so the game may reuse its memory, as OpenGL allows.
//! What a command does not take by a pointer (mapped buffers) follows OpenGL's rule: the game does not write again what
//! queued work may still read before it synchronizes, and every synchronization drains the queue.
//!
//! The first failure of a queued command is kept; later ones are skipped, and the next synchronous command reports it.
use super::answers::Answers;
use crate::graphics::stream::Args;
use std::{
    cell::{Cell, UnsafeCell},
    ffi::{CStr, c_char, c_void},
    hint, ptr, slice,
    sync::{
        Arc, Condvar, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, AtomicPtr, AtomicU32, AtomicU64, Ordering::*},
    },
    thread,
    time::{Duration, Instant},
};

/// How the pointer arguments of a command are copied.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Kind {
    /// Not queued.
    Synchronous,
    Values,
    /// (location, count, values): so many 4-byte values for each.
    Uniforms(u64),
    /// (count, names).
    Names,
    /// (first, count, names or null).
    NamesFrom,
    /// (mode, counts, type, indices, draws, and maybe base vertices).
    MultiDraw {
        base_vertex: bool,
    },
    /// (buffer, draw buffer, value).
    ClearBuffer,
    /// (mode, type, commands, draws, stride, vertex buffers).
    BindlessDraws,
    /// (buffer, offset, bytes, data); large ones are not queued.
    BufferBytes,
    /// Only values; a query (this argument) begins.
    Begins(usize),
    /// (query, what, room for the answer): not queued, but maybe known. `wide`: 64 bits.
    Asks {
        wide: bool,
    },
    /// Not queued; no query is known any more.
    DeletesQueries,
}
/// Every entry was checked against its handler (vk_gl_frame.cpp): no result, and no memory of the game read but what its
/// kind names.
#[rustfmt::skip]
fn kind(name: &CStr) -> Kind {
    match name.to_bytes() {
        b"glUseProgram" | b"glBindVertexArray" | b"glVertexArrayAttribFormat" | b"glVertexAttribFormat" | b"glVertexArrayAttribBinding"
        | b"glVertexAttribBinding" | b"glVertexArrayVertexBuffer" | b"glBindVertexBuffer" | b"glEnableVertexArrayAttrib" | b"glDisableVertexArrayAttrib"
        | b"glVertexAttribPointer" | b"glVertexAttribIPointer" | b"glVertexAttribFormatNV" | b"glEnableVertexArrayEXT" | b"glDisableVertexArrayEXT"
        | b"glEnableClientState" | b"glDisableClientState" | b"glBufferAddressRangeNV" | b"glBindBufferRange" | b"glBindBufferBase" | b"glBindBuffer"
        | b"glEnable" | b"glDisable" | b"glEnablei" | b"glDisablei" | b"glViewport" | b"glScissor" | b"glDepthFunc" | b"glDepthMask" | b"glColorMask"
        | b"glColorMaski" | b"glBlendFuncSeparate" | b"glBlendEquation" | b"glBlendEquationSeparate" | b"glStencilFunc" | b"glStencilFuncSeparate"
        | b"glStencilOp" | b"glStencilOpSeparate" | b"glStencilMaskSeparate" | b"glCullFace" | b"glFrontFace" | b"glPolygonMode" | b"glLineWidth"
        | b"glClipControl" | b"glDepthBoundsEXT" | b"glMemoryBarrier" | b"glTextureBarrierNV"
        | b"glDrawArrays" | b"glDrawArraysInstanced" | b"glDrawElements" | b"glDrawElementsInstanced" | b"glDrawElementsBaseVertex"
        | b"glDrawElementsInstancedBaseVertex" | b"glDrawRangeElements" | b"glDispatchCompute"
        | b"glUniform1f" | b"glUniform2f" | b"glUniform3f" | b"glUniform4f" | b"glUniform1i" | b"glUniform2i" | b"glUniform3i" | b"glUniform4i"
        | b"glUniform1ui" | b"glUniform2ui" | b"glUniform3ui" | b"glUniform4ui"
        | b"glActiveTexture" | b"glBindSampler" | b"glBindMultiTextureEXT" | b"glBindImageTexture" | b"glBindFramebuffer" | b"glReadBuffer"
        | b"glClear" | b"glClearColor" | b"glClearDepthf" | b"glClearStencil" | b"glClearBufferfi" | b"glBlitFramebuffer" | b"glCopyImageSubData"
        | b"glCopyNamedBufferSubData"
        | b"glEndQuery" | b"glDeleteSync" | b"glPushDebugGroup" | b"glPopDebugGroup" => Kind::Values,
        b"glQueryCounter" => Kind::Begins(0),
        b"glBeginQuery" => Kind::Begins(1),
        b"glGetQueryObjectiv" | b"glGetQueryObjectuiv" => Kind::Asks { wide: false },
        b"glGetQueryObjectui64v" => Kind::Asks { wide: true },
        b"glDeleteQueries" => Kind::DeletesQueries,
        b"glUniform1fv" | b"glUniform1iv" | b"glUniform1uiv" => Kind::Uniforms(1),
        b"glUniform2fv" | b"glUniform2iv" | b"glUniform2uiv" => Kind::Uniforms(2),
        b"glUniform3fv" | b"glUniform3iv" | b"glUniform3uiv" => Kind::Uniforms(3),
        b"glUniform4fv" | b"glUniform4iv" | b"glUniform4uiv" => Kind::Uniforms(4),
        b"glDrawBuffers" => Kind::Names,
        b"glBindTextures" | b"glBindSamplers" => Kind::NamesFrom,
        b"glMultiDrawElements" => Kind::MultiDraw { base_vertex: false },
        b"glMultiDrawElementsBaseVertex" => Kind::MultiDraw { base_vertex: true },
        b"glClearBufferfv" | b"glClearBufferiv" | b"glClearBufferuiv" => Kind::ClearBuffer,
        b"glMultiDrawElementsIndirectBindlessNV" => Kind::BindlessDraws,
        b"glNamedBufferSubData" => Kind::BufferBytes,
        _ => Kind::Synchronous,
    }
}
/// The arguments that point to memory of the game, with the bytes each reaches.
type Reach = [(usize, u64); 3];
impl Kind {
    /// None: the command is not queued with these arguments.
    fn reach(self, i: &[u64; 16]) -> Option<Reach> {
        /* the arguments are 32-bit integers of the caller; what is beyond their upper half is not said */
        let count = |at: usize, most: u64| u64::try_from(i[at] as i32).ok().filter(|&n| n <= most);
        const GL_COLOR: u32 = 0x1800;
        let none = (0, 0);
        Some(match self {
            Self::Synchronous | Self::Asks { .. } | Self::DeletesQueries => return None,
            Self::Values | Self::Begins(_) => [none; 3],
            Self::Uniforms(values) => [(2, count(1, 4096)? * values * 4), none, none],
            Self::Names => [(1, count(0, 64)? * 4), none, none],
            Self::NamesFrom => [(2, count(1, 256)? * 4), none, none],
            Self::MultiDraw { base_vertex } => {
                let n = count(4, 65536)?;
                [(1, n * 4), (3, n * 8), (5, if base_vertex { n * 4 } else { 0 })]
            }
            Self::ClearBuffer => [(2, if i[0] as u32 == GL_COLOR { 16 } else { 4 }), none, none],
            Self::BindlessDraws => {
                let (draws, buffers) = (count(3, 65536)?, count(5, 16)?);
                let stride = match count(4, 4096)? {
                    0 => 24 + 24 * (1 + buffers),
                    given => given,
                };
                [(2, draws * stride), none, none]
            }
            Self::BufferBytes => [(3, Some(i[2]).filter(|&n| n <= 65536 && i[3] != 0)?), none, none],
        })
    }
}

/// The commands that are written by `lane`, with so many arguments: most of a battle's. Only integers, nothing behind a
/// pointer, nothing that another part of the queue has to know. 0: not one of them.
#[rustfmt::skip]
pub fn short(name: &CStr) -> u32 {
    match name.to_bytes() {
        b"glUseProgram" | b"glBindVertexArray" | b"glVertexArrayAttribBinding" | b"glVertexAttribBinding" | b"glBindVertexBuffer"
        | b"glEnableVertexArrayAttrib" | b"glDisableVertexArrayAttrib" | b"glEnableVertexArrayEXT" | b"glDisableVertexArrayEXT"
        | b"glEnableClientState" | b"glDisableClientState" | b"glBufferAddressRangeNV" | b"glBindBufferBase" | b"glEnable" | b"glDisable"
        | b"glEnablei" | b"glDisablei" | b"glViewport" | b"glScissor" | b"glDepthFunc" | b"glDepthMask" | b"glColorMask" | b"glBlendFuncSeparate"
        | b"glBlendEquation" | b"glBlendEquationSeparate" | b"glStencilFunc" | b"glStencilFuncSeparate" | b"glStencilOp" | b"glStencilOpSeparate"
        | b"glStencilMaskSeparate" | b"glCullFace" | b"glFrontFace" | b"glPolygonMode" | b"glMemoryBarrier" | b"glTextureBarrierNV"
        | b"glDrawArrays" | b"glDrawArraysInstanced" | b"glDrawElements" | b"glDispatchCompute" | b"glUniform1i" | b"glUniform2i" | b"glUniform3i"
        | b"glUniform1ui" | b"glUniform2ui" | b"glUniform3ui" | b"glActiveTexture" | b"glBindSampler" | b"glBindMultiTextureEXT"
        | b"glBindFramebuffer" => 4,
        b"glVertexArrayAttribFormat" | b"glVertexAttribFormat" | b"glVertexArrayVertexBuffer" | b"glVertexAttribPointer"
        | b"glVertexAttribIPointer" | b"glVertexAttribFormatNV" | b"glBindBufferRange" | b"glColorMaski" | b"glDrawElementsInstanced"
        | b"glDrawElementsBaseVertex" | b"glDrawElementsInstancedBaseVertex" | b"glDrawRangeElements" | b"glUniform4i" | b"glUniform4ui"
        | b"glBindImageTexture" => 8,
        _ => 0,
    }
}

/// The ring's unit: every record begins at one.
#[repr(C, align(16))]
struct Unit(UnsafeCell<[u8; UNIT as usize]>);
const UNIT: u64 = 16;
/// Bytes executed between two notes of it.
const TOLD_EVERY: u64 = 4096;
/// Followed by the bytes its arguments point to. Without a name it is what is left at the ring's end.
#[repr(C)]
struct Record {
    head: RecordHead,
    args: Args,
}
#[repr(C)]
#[derive(Clone, Copy)]
struct RecordHead {
    bytes: u32,
    /// With `lane`, how many arguments follow instead of `Args`; else 0.
    short: u32,
    name: *const c_char,
}
const _: () = assert!(size_of::<RecordHead>() as u64 == UNIT && (size_of::<Record>() as u64).is_multiple_of(UNIT));

/// On a cache line of its own.
#[repr(align(64))]
#[derive(Default)]
struct Apart<T>(T);
/// `gl_call` of the executor.
pub type Execute = unsafe extern "C" fn(executor: *mut c_void, name: *const c_char, args: *const Args, result: *mut u64) -> u32;
struct Shared {
    ring: Box<[Unit]>,
    /// Bytes written by the game's thread, and executed by the stream's.
    written: Apart<AtomicU64>,
    executed: Apart<AtomicU64>,
    asleep: Apart<AtomicBool>,
    draining: AtomicBool,
    stop: AtomicBool,
    lock: Mutex<()>,
    work: Condvar,
    idle: Condvar,
    /// The first failure and its command.
    failure: AtomicU32,
    failed: AtomicPtr<c_char>,
    execute: Execute,
    executor: *mut c_void,
    /// How often the thread looks for the next command before it sleeps.
    spins: u32,
}
// SAFETY: a part of the ring is written by the game's thread before `written` says so, and read by the stream's before
// `executed` says so. The executor is used by the stream's thread while commands are queued, as `start` asks.
unsafe impl Send for Shared {}
// SAFETY: as above.
unsafe impl Sync for Shared {}
impl Shared {
    fn bytes(&self) -> u64 {
        self.ring.len() as u64 * UNIT
    }
    /// The place of this position, and the bytes from there to the ring's end.
    fn at(&self, position: u64) -> (*mut u8, u64) {
        let offset = position & (self.bytes() - 1); /* a power of two */
        let from = &self.ring[(offset / UNIT) as usize..];
        (from.as_ptr().cast_mut().cast(), self.bytes() - offset)
    }
    fn busy(&self) -> bool {
        self.executed.0.load(Acquire) != self.written.0.load(Acquire)
    }
    fn locked(&self) -> MutexGuard<'_, ()> {
        self.lock.lock().unwrap_or_else(PoisonError::into_inner)
    }
    fn wake(&self) {
        let _held = self.locked();
        self.work.notify_one();
    }
    fn pause(&self, on: &Condvar, held: MutexGuard<'_, ()>, most: u64) {
        drop(on.wait_timeout(held, Duration::from_millis(most)).unwrap_or_else(PoisonError::into_inner));
    }
    /// The stream's thread.
    fn run(&self) {
        ON_STREAM.set(true);
        loop {
            let mut at = self.executed.0.load(Relaxed);
            let mut end = self.written.0.load(Acquire);
            /* the next command usually comes within microseconds */
            for _ in 0..self.spins {
                if at != end {
                    break;
                }
                hint::spin_loop();
                end = self.written.0.load(Acquire);
            }
            if at == end {
                if !self.sleep(at) {
                    return;
                }
                continue;
            }
            /* The game's thread reads the position when it waits: not to be told of each command keeps the line with this one. */
            let mut told = at;
            while at != end {
                at += self.execute(at);
                if at == end || at - told >= TOLD_EVERY {
                    self.executed.0.store(at, Release);
                    told = at;
                }
            }
            if self.draining.load(SeqCst) && !self.busy() {
                let _held = self.locked();
                self.idle.notify_all();
            }
        }
    }
    /// Until there is more than `at`. False: there will not be.
    fn sleep(&self, at: u64) -> bool {
        let mut held = self.locked();
        if self.draining.load(SeqCst) {
            self.idle.notify_all();
        }
        self.asleep.0.store(true, SeqCst);
        while self.written.0.load(SeqCst) == at && !self.stop.load(SeqCst) {
            /* a wake can be missed in the moment before `asleep` is seen */
            held = self.work.wait_timeout(held, Duration::from_millis(1)).unwrap_or_else(PoisonError::into_inner).0;
        }
        self.asleep.0.store(false, Relaxed);
        self.written.0.load(Acquire) != at
    }
    /// The command at this position; its bytes.
    fn execute(&self, at: u64) -> u64 {
        let place = self.at(at).0;
        // SAFETY: `at` is before `written`: a record is there, whole if it has a name, until `executed` passes it.
        unsafe {
            let RecordHead { bytes, short, name } = place.cast::<RecordHead>().read();
            if !name.is_null() && self.failure.load(Relaxed) == 0 {
                let mut whole = Args { i: [0; 16], x: [0; 4] };
                let args = if short == 0 {
                    &raw const (*place.cast::<Record>()).args
                } else {
                    let given = place.add(size_of::<RecordHead>()).cast::<u64>();
                    whole.i[..4].copy_from_slice(slice::from_raw_parts(given, 4));
                    if short > 4 {
                        whole.i[4..8].copy_from_slice(slice::from_raw_parts(given.add(4), 4));
                    }
                    &raw const whole
                };
                let status = (self.execute)(self.executor, name, args, &mut 0);
                if status != 0 {
                    self.failed.store(name.cast_mut(), Relaxed);
                    self.failure.store(status, Release);
                }
            }
            bytes.into()
        }
    }
}
thread_local!(static ON_STREAM: Cell<bool> = const { Cell::new(false) });
/// This is a stream's thread.
pub fn on_stream_thread() -> bool {
    ON_STREAM.get()
}

/// What the game's thread did, for the log.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Counts {
    queued: u64,
    copied_bytes: u64,
    drains: u64,
    waits: u64,
    wait_ns: u64,
    full: u64,
}
/// The game's side: one thread.
pub struct Queue {
    shared: Arc<Shared>,
    thread: Option<thread::JoinHandle<()>>,
    /// The kinds of the commands, by the address of their name (each is one constant of the game's table).
    kinds: Box<[(*const c_char, Kind); KINDS]>,
    /// What the stream's thread had executed when this one last looked: at least that much is free.
    executed: u64,
    /// What the device said of the game's queries at the end of the last image.
    pub answers: Answers,
    counts: Counts,
}
const KINDS: usize = 512;

impl Queue {
    /// A ring of `bytes`, or the next power of two.
    ///
    /// # Safety
    /// `execute` takes `executor` on another thread, for as long as commands are queued.
    pub unsafe fn start(execute: Execute, executor: *mut c_void, bytes: u64, spins: u32) -> Option<Self> {
        let shared = Arc::new(Shared {
            ring: (0..(bytes / UNIT).max(1024).next_power_of_two()).map(|_| Unit(UnsafeCell::new([0; UNIT as usize]))).collect(),
            written: Default::default(),
            executed: Default::default(),
            asleep: Default::default(),
            draining: AtomicBool::new(false),
            stop: AtomicBool::new(false),
            lock: Mutex::new(()),
            work: Condvar::new(),
            idle: Condvar::new(),
            failure: AtomicU32::new(0),
            failed: AtomicPtr::new(ptr::null_mut()),
            execute,
            executor,
            spins,
        });
        let theirs = shared.clone();
        let thread = thread::Builder::new().name("fgo-vk-stream".into()).spawn(move || theirs.run()).ok()?;
        crate::host::ahead_of_others(&thread);
        Some(Self { shared, thread: Some(thread), kinds: Box::new([(ptr::null(), Kind::Synchronous); KINDS]), executed: 0, answers: Answers::default(), counts: Counts::default() })
    }
    /// # Safety
    /// A constant C string.
    unsafe fn kind(&mut self, name: *const c_char) -> Kind {
        let address = name.addr();
        let slot = &mut self.kinds[(address >> 3 ^ address >> 12) % KINDS];
        if slot.0 != name {
            // SAFETY: the caller's.
            *slot = (name, kind(unsafe { CStr::from_ptr(name) }));
        }
        slot.1
    }
    /// Queues the command, or answers it. False: it has to be called now.
    ///
    /// # Safety
    /// A command of OpenGL (its name a constant) and arguments it accepts.
    pub unsafe fn defer(&mut self, name: *const c_char, args: &Args) -> bool {
        if self.shared.failure.load(Relaxed) != 0 {
            return false; /* the synchronous way reports it */
        }
        // SAFETY: the caller's name.
        let kind = unsafe { self.kind(name) };
        match kind {
            Kind::Begins(query) => self.answers.begun(args.i[query] as u32),
            Kind::DeletesQueries => self.answers.forget(),
            Kind::Asks { wide } => {
                let out = ptr::with_exposed_provenance_mut::<u8>(args.i[2] as usize);
                let Some(value) = (!out.is_null()).then_some(args.i[0] as u32).and_then(|name| self.answers.ask(name, args.i[1] as u32)) else {
                    return false;
                };
                // SAFETY: the caller's: room for the answer of this command.
                unsafe { if wide { out.cast::<u64>().write_unaligned(value) } else { out.cast::<u32>().write_unaligned(value.min(u32::MAX.into()) as u32) } }
                return true;
            }
            _ => {}
        }
        let Some(reach) = kind.reach(&args.i) else { return false };
        let taken = reach.map(|(at, bytes)| (at, if args.i[at] == 0 { 0 } else { bytes }));
        let copied: u64 = taken.iter().map(|t| t.1).sum();
        let bytes = size_of::<Record>() as u64 + taken.iter().map(|t| t.1.next_multiple_of(UNIT)).sum::<u64>();
        if bytes > self.shared.bytes() / 4 {
            return false;
        }
        let at = self.room(bytes);
        let place = self.shared.at(at).0;
        // SAFETY: `room` gave these bytes, in one piece, to this thread until `written` passes them. The game's memory
        // has what the command would read.
        unsafe {
            let record = place.cast::<Record>();
            record.write(Record { head: RecordHead { bytes: bytes as u32, short: 0, name }, args: Args { i: args.i, x: args.x } });
            let mut to = place.add(size_of::<Record>());
            for (argument, bytes) in taken {
                if bytes != 0 {
                    ptr::copy_nonoverlapping(args.i[argument] as usize as *const u8, to, bytes as usize);
                    (*record).args.i[argument] = to.expose_provenance() as u64;
                    to = to.add(bytes.next_multiple_of(UNIT) as usize);
                }
            }
        }
        self.counts.queued += 1;
        self.counts.copied_bytes += copied;
        self.publish(at + bytes);
        true
    }
    /// Queues a command of `short` (which said how many arguments) straight from the registers and the stack of the game: the
    /// first four, and where the others are. False: it did not, and `defer` tells what to do.
    ///
    /// # Safety
    /// As for `defer`; four more arguments are at `others` when `arguments` is 8.
    pub unsafe fn lane(&mut self, name: *const c_char, arguments: u32, first: [u64; 4], others: *const u64) -> bool {
        if self.shared.failure.load(Relaxed) != 0 {
            return false;
        }
        let bytes = UNIT + 8 * u64::from(arguments);
        let at = self.room(bytes);
        let place = self.shared.at(at).0;
        // SAFETY: as in `defer`.
        unsafe {
            place.cast::<RecordHead>().write(RecordHead { bytes: bytes as u32, short: arguments, name });
            let to = place.add(size_of::<RecordHead>()).cast::<[u64; 4]>();
            to.write(first);
            if arguments > 4 {
                to.add(1).write(others.cast::<[u64; 4]>().read_unaligned());
            }
        }
        self.counts.queued += 1;
        self.publish(at + bytes);
        true
    }
    /// The sleeping flag is read without a fence: a wake missed at that moment is made up for by the next command, by any
    /// `drain`, or by the thread's own short sleep.
    fn publish(&self, end: u64) {
        self.shared.written.0.store(end, Release);
        if self.shared.asleep.0.load(Relaxed) {
            self.shared.wake();
        }
    }
    /// So many bytes in one piece; their position.
    fn room(&mut self, bytes: u64) -> u64 {
        let shared = &*self.shared;
        let at = shared.written.0.load(Relaxed);
        let (place, to_end) = shared.at(at);
        let skipped = if bytes <= to_end { 0 } else { to_end };
        let full = |executed: u64| shared.bytes() - (at - executed) < skipped + bytes;
        if full(self.executed) {
            self.executed = shared.executed.0.load(Acquire);
        }
        if full(self.executed) {
            self.counts.full += 1;
            shared.wake();
            while full(self.executed) {
                hint::spin_loop();
                self.executed = shared.executed.0.load(Acquire);
            }
        }
        if skipped != 0 {
            // SAFETY: this thread's, as in `defer`: a record's head is one unit.
            unsafe { place.cast::<RecordHead>().write(RecordHead { bytes: skipped as u32, short: 0, name: ptr::null() }) }
            self.publish(at + skipped);
        }
        at + skipped
    }
    /// Until every queued command was executed: from here on the device is the calling thread's.
    pub fn drain(&mut self) {
        self.counts.drains += 1;
        let shared = &*self.shared;
        if !shared.busy() {
            return;
        }
        self.counts.waits += 1;
        let start = Instant::now();
        if shared.asleep.0.load(SeqCst) {
            shared.wake();
        }
        for _ in 0..20_000 {
            if !shared.busy() {
                break;
            }
            hint::spin_loop();
        }
        if shared.busy() {
            shared.draining.store(true, SeqCst);
            while shared.busy() {
                let held = shared.locked();
                if shared.busy() {
                    shared.pause(&shared.idle, held, 2);
                }
            }
            shared.draining.store(false, Relaxed);
        }
        self.counts.wait_ns += start.elapsed().as_nanos() as u64;
    }
    /// The first failure and its command, once the queue is drained.
    pub fn failure(&self) -> Option<(u32, *const c_char)> {
        let status = self.shared.failure.load(Acquire);
        (status != 0).then(|| (status, self.shared.failed.load(Relaxed).cast_const()))
    }
    /// Executes what is queued, then ends the thread.
    pub fn stop(mut self) -> Counts {
        self.drain();
        self.shared.stop.store(true, SeqCst);
        self.shared.wake();
        if let Some(thread) = self.thread.take() {
            _ = thread.join();
        }
        self.counts
    }
}
