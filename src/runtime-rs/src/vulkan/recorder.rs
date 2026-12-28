//! Command recording on a second thread (`FGO_VK_THREADED_RECORD=1`; `vk_recorder.cpp` is the C++ version).
//!
//! The thread that runs the game's graphics commands keeps creating objects, updating descriptor sets and presenting. Only
//! the command buffer's work moves: every vkCmd entry of the function table is replaced by one that keeps the call, with a
//! copy of the arrays its pointers reach, in a batch; the recording thread replays the batches in the same order, and
//! begins, ends and submits the command buffers.
//!
//! Vulkan's threading rules, as applied here:
//! - command pools and buffers are used by the recording thread only, and a pool is reset after the GPU completed its
//!   previous submission (the other thread waits for that before it asks for the reset);
//! - the queue is used by the recording thread for submissions and by the other one to present and to wait until the
//!   device is idle, never at the same time: those calls first wait until the recorder is idle;
//! - descriptor sets are written before the bind that uses them is kept, and never again while in use;
//! - whatever a thread waits for is first submitted.
//!
//! Batches change hands through a mutex, which orders the writes to staging memory before their use.
use super::funcs::Funcs;
use ash::vk;
use std::{
    collections::VecDeque,
    ffi::c_void,
    marker::PhantomData,
    mem, ptr,
    sync::{
        Arc, Condvar, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicPtr, Ordering},
    },
    thread,
};

/// Bytes a batch may hold before it goes to the recording thread: about 420 commands of the game.
const ENOUGH: usize = 28 * 1024;

/// Values kept in a batch's `data`; none is the null pointer.
struct Kept<T> {
    at: u32,
    count: u32,
    of: PhantomData<fn() -> T>,
}
/// Work of an SDK that records with its own Vulkan entry points.
pub struct Foreign {
    pub run: unsafe extern "C" fn(user: *mut c_void, vk::CommandBuffer, *const Funcs),
    pub drop: unsafe extern "C" fn(user: *mut c_void),
    pub user: *mut c_void,
}
impl Drop for Foreign {
    fn drop(&mut self) {
        // SAFETY: what was given with this function, once.
        unsafe { (self.drop)(self.user) }
    }
}
/// A command buffer to end and submit: `serial` is what the timeline signals when it is done.
pub struct Submission {
    pub cmd: vk::CommandBuffer,
    pub serial: u64,
    pub queue: vk::Queue,
    pub timeline: vk::Semaphore,
    pub wait: vk::Semaphore,
    pub signal: vk::Semaphore,
}

macro_rules! given {
    (($kind:ty)) => { $kind };
    ([$kind:ty; $count:ident]) => { *const $kind };
}
macro_rules! kept {
    (($kind:ty)) => { $kind };
    ([$kind:ty; $count:ident]) => { Kept<$kind> };
}
macro_rules! keep {
    ($data:ident, $arg:ident, ($kind:ty)) => {
        $arg
    };
    ($data:ident, $arg:ident, [$kind:ty; $count:ident]) => {
        keep($data, $arg, $count as usize)
    };
}
macro_rules! back {
    ($data:ident, $arg:ident, ($kind:ty)) => {
        $arg
    };
    ($data:ident, $arg:ident, [$kind:ty; $count:ident]) => {
        $arg.find($data)
    };
}
/// Commands whose arguments are values, `name(type)`, or arrays, `name[type; name of the count]`.
macro_rules! commands {
    ($($name:ident($($arg:ident $kind:tt),*);)*) => {
        #[allow(clippy::enum_variant_names)]
        enum Op {
            $($name { $($arg: kept!($kind)),* },)*
            Barrier { flags: vk::DependencyFlags, memory: Kept<vk::MemoryBarrier2<'static>>, buffers: Kept<vk::BufferMemoryBarrier2<'static>>, images: Kept<vk::ImageMemoryBarrier2<'static>> },
            /// The structure without its pointers.
            Rendering { info: Kept<vk::RenderingInfo<'static>>, color: Kept<Attachment>, depth: Kept<Attachment>, stencil: Kept<Attachment> },
            Begin { device: vk::Device, pool: vk::CommandPool, cmd: vk::CommandBuffer },
            Submit(Box<Submission>),
            Foreign(Box<Foreign>),
        }
        mod encoders {
            use super::*;
            $(#[allow(non_snake_case, clippy::too_many_arguments)]
            pub unsafe extern "system" fn $name(_: vk::CommandBuffer, $($arg: given!($kind)),*) {
                // SAFETY: Vulkan's rule for a command: one thread at a time records into a command buffer.
                let Some(recorder) = (unsafe { running() }) else { return };
                #[allow(unused_variables)]
                let data = &mut recorder.batch.data;
                // SAFETY: the arrays have as many values as the command says.
                #[allow(unused_unsafe)] /* a command without arrays */
                let op = unsafe { Op::$name { $($arg: keep!(data, $arg, $kind)),* } };
                recorder.put(op);
            })*
        }
        impl Op {
            /// # Safety
            /// Only the recording thread uses its command buffer; `data` is that of the command's batch.
            unsafe fn run(self, r: &mut Replay, data: &[u64]) {
                match self {
                    $(Self::$name { $($arg),* } => if let Some(f) = r.shared.real.$name {
                        // SAFETY: the caller's call, made later with the same values.
                        unsafe { f(r.cmd, $(back!(data, $arg, $kind)),*) }
                    },)*
                    // SAFETY: as above.
                    other => unsafe { other.run_other(r, data) },
                }
            }
        }
        /// Every command the driver has goes through its encoder.
        fn redirect(table: &mut Funcs) {
            $(if table.$name.is_some() { table.$name = Some(encoders::$name) })*
            if table.CmdPipelineBarrier2.is_some() { table.CmdPipelineBarrier2 = Some(barrier) }
            if table.CmdBeginRendering.is_some() { table.CmdBeginRendering = Some(begin_rendering) }
        }
    };
}
type Attachment = vk::RenderingAttachmentInfo<'static>;
commands! {
    CmdDraw(vertices(u32), instances(u32), first(u32), first_instance(u32));
    CmdDrawIndexed(indices(u32), instances(u32), first(u32), vertex(i32), first_instance(u32));
    CmdDispatch(x(u32), y(u32), z(u32));
    CmdBindPipeline(point(vk::PipelineBindPoint), pipeline(vk::Pipeline));
    CmdBindIndexBuffer(buffer(vk::Buffer), offset(u64), kind(vk::IndexType));
    CmdEndRendering();
    CmdSetCullMode(v(vk::CullModeFlags));
    CmdSetFrontFace(v(vk::FrontFace));
    CmdSetPrimitiveTopology(v(vk::PrimitiveTopology));
    CmdSetDepthTestEnable(v(vk::Bool32));
    CmdSetDepthWriteEnable(v(vk::Bool32));
    CmdSetDepthCompareOp(v(vk::CompareOp));
    CmdSetStencilTestEnable(v(vk::Bool32));
    CmdSetStencilOp(face(vk::StencilFaceFlags), fail(vk::StencilOp), pass(vk::StencilOp), depth_fail(vk::StencilOp), compare(vk::CompareOp));
    CmdSetStencilCompareMask(face(vk::StencilFaceFlags), v(u32));
    CmdSetStencilWriteMask(face(vk::StencilFaceFlags), v(u32));
    CmdSetStencilReference(face(vk::StencilFaceFlags), v(u32));
    CmdSetPrimitiveRestartEnable(v(vk::Bool32));
    CmdSetRasterizerDiscardEnable(v(vk::Bool32));
    CmdSetDepthBiasEnable(v(vk::Bool32));
    CmdSetLineWidth(v(f32));
    CmdSetDepthBounds(low(f32), high(f32));
    CmdSetDepthBoundsTestEnable(v(vk::Bool32));
    CmdSetBlendConstants(rgba[[f32; 4]; ONE]);
    CmdWriteTimestamp2(stage(vk::PipelineStageFlags2), pool(vk::QueryPool), at(u32));
    CmdBeginQuery(pool(vk::QueryPool), at(u32), flags(vk::QueryControlFlags));
    CmdEndQuery(pool(vk::QueryPool), at(u32));
    CmdResetQueryPool(pool(vk::QueryPool), first(u32), n(u32));
    CmdFillBuffer(buffer(vk::Buffer), offset(u64), size(u64), v(u32));
    CmdSetViewport(first(u32), n(u32), v[vk::Viewport; n]);
    CmdSetScissor(first(u32), n(u32), v[vk::Rect2D; n]);
    CmdBindVertexBuffers2(first(u32), n(u32), buffers[vk::Buffer; n], offsets[u64; n], sizes[u64; n], strides[u64; n]);
    CmdBindDescriptorSets(point(vk::PipelineBindPoint), layout(vk::PipelineLayout), first(u32), n(u32), sets[vk::DescriptorSet; n], m(u32), dynamic[u32; m]);
    CmdPushConstants(layout(vk::PipelineLayout), stages(vk::ShaderStageFlags), offset(u32), size(u32), bytes[c_void; size]);
    CmdUpdateBuffer(buffer(vk::Buffer), offset(u64), size(u64), bytes[c_void; size]);
    CmdCopyBuffer(from(vk::Buffer), to(vk::Buffer), n(u32), regions[vk::BufferCopy; n]);
    CmdCopyBufferToImage(from(vk::Buffer), to(vk::Image), layout(vk::ImageLayout), n(u32), regions[vk::BufferImageCopy; n]);
    CmdCopyImageToBuffer(from(vk::Image), layout(vk::ImageLayout), to(vk::Buffer), n(u32), regions[vk::BufferImageCopy; n]);
    CmdCopyImage(from(vk::Image), a(vk::ImageLayout), to(vk::Image), b(vk::ImageLayout), n(u32), regions[vk::ImageCopy; n]);
    CmdBlitImage(from(vk::Image), a(vk::ImageLayout), to(vk::Image), b(vk::ImageLayout), n(u32), regions[vk::ImageBlit; n], filter(vk::Filter));
    CmdClearColorImage(image(vk::Image), layout(vk::ImageLayout), v[vk::ClearColorValue; ONE], n(u32), ranges[vk::ImageSubresourceRange; n]);
    CmdClearDepthStencilImage(image(vk::Image), layout(vk::ImageLayout), v[vk::ClearDepthStencilValue; ONE], n(u32), ranges[vk::ImageSubresourceRange; n]);
    CmdClearAttachments(n(u32), attachments[vk::ClearAttachment; n], m(u32), rects[vk::ClearRect; m]);
    CmdSetColorBlendEnableEXT(first(u32), n(u32), v[vk::Bool32; n]);
    CmdSetColorBlendEquationEXT(first(u32), n(u32), v[vk::ColorBlendEquationEXT; n]);
    CmdSetColorWriteMaskEXT(first(u32), n(u32), v[vk::ColorComponentFlags; n]);
}
const ONE: u32 = 1;
const _: () = assert!(size_of::<Op>() <= 64);

/// # Safety
/// `from` is null or has `count` values without pointers of their own, or whose pointers outlive the batch.
unsafe fn keep<T>(data: &mut Vec<u64>, from: *const T, count: usize) -> Kept<T> {
    const { assert!(align_of::<T>() <= align_of::<u64>()) }
    let none = Kept { at: 0, count: 0, of: PhantomData };
    if from.is_null() || count == 0 {
        return none;
    }
    let (at, bytes) = (data.len(), size_of::<T>() * count);
    data.resize(at + bytes.div_ceil(8), 0);
    // SAFETY: the caller's values, and the room just made.
    unsafe { ptr::copy_nonoverlapping(from.cast::<u8>(), data[at..].as_mut_ptr().cast::<u8>(), bytes) }
    Kept { at: at as u32, count: count as u32, ..none }
}
impl<T> Kept<T> {
    fn find(&self, data: &[u64]) -> *const T {
        if self.count == 0 { ptr::null() } else { data[self.at as usize..].as_ptr().cast() }
    }
}

#[derive(Default)]
struct Batch {
    ops: Vec<Op>,
    data: Vec<u64>,
}
// SAFETY: handles, copied values and what `Foreign` was given to be used on the recording thread.
unsafe impl Send for Batch {}

struct State {
    pending: VecDeque<Batch>,
    spare: Vec<Batch>,
    pushed: u64,
    done: u64,
    stop: bool,
    submitted: u64,
    failure: vk::Result,
}
struct Shared {
    /// The driver's own functions.
    real: Funcs,
    state: Mutex<State>,
    work: Condvar,
    idle: Condvar,
}
impl Shared {
    fn state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }
    fn failed(state: &mut State, result: vk::Result) {
        if state.failure == vk::Result::SUCCESS {
            state.failure = result;
        }
    }
}
/// The recording thread's side.
struct Replay {
    shared: Arc<Shared>,
    cmd: vk::CommandBuffer,
}
// SAFETY: a handle, used by whichever thread replays.
unsafe impl Send for Replay {}
impl Replay {
    fn batch(&mut self, batch: &mut Batch) {
        for op in batch.ops.drain(..) {
            // SAFETY: this thread is the one that records; the batch keeps its data until the end.
            unsafe { op.run(self, &batch.data) }
        }
        batch.data.clear();
    }
    fn until_stopped(mut self) {
        let shared = self.shared.clone();
        loop {
            let waiting = shared.work.wait_while(shared.state(), |s| !s.stop && s.pending.is_empty());
            let Some(mut batch) = waiting.unwrap_or_else(PoisonError::into_inner).pending.pop_front() else { return };
            self.batch(&mut batch);
            let mut state = shared.state();
            state.done += 1;
            state.spare.push(batch);
            drop(state);
            shared.idle.notify_all();
        }
    }
}
impl Op {
    /// # Safety
    /// As `run`.
    unsafe fn run_other(self, r: &mut Replay, data: &[u64]) {
        let shared = r.shared.clone();
        let real = &shared.real;
        match self {
            Self::Barrier { flags, memory, buffers, images } => {
                let info = vk::DependencyInfo {
                    dependency_flags: flags,
                    memory_barrier_count: memory.count,
                    p_memory_barriers: memory.find(data),
                    buffer_memory_barrier_count: buffers.count,
                    p_buffer_memory_barriers: buffers.find(data),
                    image_memory_barrier_count: images.count,
                    p_image_memory_barriers: images.find(data),
                    ..Default::default()
                };
                if let Some(f) = real.CmdPipelineBarrier2 {
                    // SAFETY: the caller's command, its arrays in `data`.
                    unsafe { f(r.cmd, &info) }
                }
            }
            Self::Rendering { info, color, depth, stencil } => {
                // SAFETY: kept by `begin_rendering`, always one.
                let info = vk::RenderingInfo {
                    p_next: ptr::null(),
                    p_color_attachments: color.find(data),
                    p_depth_attachment: depth.find(data),
                    p_stencil_attachment: stencil.find(data),
                    ..unsafe { *info.find(data) }
                };
                if let Some(f) = real.CmdBeginRendering {
                    // SAFETY: as above.
                    unsafe { f(r.cmd, &info) }
                }
            }
            Self::Begin { device, pool, cmd } => {
                let result = begin(real, device, pool, cmd).err().unwrap_or(vk::Result::SUCCESS);
                r.cmd = cmd;
                Shared::failed(&mut shared.state(), result);
            }
            Self::Submit(s) => {
                let result = submit(real, &s);
                r.cmd = vk::CommandBuffer::null();
                let mut state = shared.state();
                Shared::failed(&mut state, result);
                state.submitted = state.submitted.max(s.serial);
            }
            // SAFETY: the function and what was given with it, on the recording thread.
            Self::Foreign(f) => unsafe { (f.run)(f.user, r.cmd, real) },
            _ => unreachable!("run() has every other command"),
        }
    }
}
/// Opens a command buffer for one submission.
pub fn begin(real: &Funcs, device: vk::Device, pool: vk::CommandPool, cmd: vk::CommandBuffer) -> Result<(), vk::Result> {
    let (Some(reset), Some(begin)) = (real.ResetCommandPool, real.BeginCommandBuffer) else { return Err(vk::Result::ERROR_INITIALIZATION_FAILED) };
    let info = vk::CommandBufferBeginInfo::default().flags(vk::CommandBufferUsageFlags::ONE_TIME_SUBMIT);
    // SAFETY: the GPU is done with this pool; only this thread uses it.
    let result = unsafe {
        _ = reset(device, pool, vk::CommandPoolResetFlags::empty());
        begin(cmd, &info)
    };
    if result == vk::Result::SUCCESS { Ok(()) } else { Err(result) }
}
fn submit(real: &Funcs, s: &Submission) -> vk::Result {
    let ended = end(real, s);
    if ended == vk::Result::SUCCESS { send(real, s) } else { ended }
}
pub fn end(real: &Funcs, s: &Submission) -> vk::Result {
    // SAFETY: the open command buffer, on the only thread that uses it.
    real.EndCommandBuffer.map_or(vk::Result::ERROR_INITIALIZATION_FAILED, |end| unsafe { end(s.cmd) })
}
pub fn send(real: &Funcs, s: &Submission) -> vk::Result {
    let Some(submit) = real.QueueSubmit2 else { return vk::Result::ERROR_INITIALIZATION_FAILED };
    let all = vk::PipelineStageFlags2::ALL_COMMANDS;
    let on = |semaphore| vk::SemaphoreSubmitInfo::default().semaphore(semaphore).stage_mask(all);
    let buffers = [vk::CommandBufferSubmitInfo::default().command_buffer(s.cmd)];
    let signals = [on(s.timeline).value(s.serial), on(s.signal)];
    let waits = [on(s.wait)];
    let some = |semaphore: vk::Semaphore| usize::from(semaphore != vk::Semaphore::null());
    let info = vk::SubmitInfo2::default()
        .command_buffer_infos(&buffers)
        .signal_semaphore_infos(&signals[..1 + some(s.signal)])
        .wait_semaphore_infos(&waits[..some(s.wait)]);
    // SAFETY: whoever else uses the queue waits until the recorder is idle.
    unsafe { submit(s.queue, 1, &info, vk::Fence::null()) }
}

/// The side that keeps the commands: one thread at a time.
pub struct Recorder {
    shared: Arc<Shared>,
    batch: Batch,
    /// `FGO_VK_THREADED_RECORD=inline`: the same batches replayed by the calling thread (to find a threading fault).
    inline: Option<Replay>,
    thread: Option<thread::JoinHandle<()>>,
    /// Commands and batches so far.
    pub ops: u64,
    pub batches: u64,
}
/// The functions of the table have no argument that could say which recorder: there is one, as there is one device.
static RUNNING: AtomicPtr<Recorder> = AtomicPtr::new(ptr::null_mut());
/// # Safety
/// One thread at a time records, and holds nothing of the recorder across commands.
unsafe fn running<'a>() -> Option<&'a mut Recorder> {
    // SAFETY: null, or the recorder `start` leaked, until `stop`.
    unsafe { RUNNING.load(Ordering::Acquire).as_mut() }
}

impl Recorder {
    /// From here on the table's commands are kept. None if a recorder is running already.
    pub fn start(table: &mut Funcs, inline: bool) -> Option<*mut Self> {
        if !RUNNING.load(Ordering::Acquire).is_null() {
            return None;
        }
        let state = State { pending: VecDeque::new(), spare: Vec::new(), pushed: 0, done: 0, stop: false, submitted: 0, failure: vk::Result::SUCCESS };
        let shared = Arc::new(Shared { real: table.clone(), state: Mutex::new(state), work: Condvar::new(), idle: Condvar::new() });
        let replay = Replay { shared: shared.clone(), cmd: vk::CommandBuffer::null() };
        let (inline, thread) = if inline {
            (Some(replay), None)
        } else {
            let thread = thread::Builder::new().name("fgo-vk-record".into()).spawn(move || replay.until_stopped()).ok()?;
            crate::host::ahead_of_others(&thread);
            (None, Some(thread))
        };
        let recorder = Box::into_raw(Box::new(Self { shared, batch: Batch::default(), inline, thread, ops: 0, batches: 0 }));
        RUNNING.store(recorder, Ordering::Release);
        redirect(table);
        Some(recorder)
    }
    /// Everything kept is recorded; the table is the driver's again.
    pub fn stop(mut self, table: &mut Funcs) -> [u64; 2] {
        self.flush();
        self.shared.state().stop = true;
        self.shared.work.notify_all();
        if let Some(thread) = self.thread.take() {
            _ = thread.join();
        }
        *table = self.shared.real.clone();
        RUNNING.store(ptr::null_mut(), Ordering::Release);
        [self.ops, self.batches]
    }
    fn put(&mut self, op: Op) {
        self.batch.ops.push(op);
        self.ops += 1;
        if self.batch.ops.len() * size_of::<Op>() + self.batch.data.len() * 8 >= ENOUGH {
            self.push();
        }
    }
    /// The batch goes to the recording thread.
    fn push(&mut self) {
        if self.batch.ops.is_empty() {
            return;
        }
        self.batches += 1;
        if let Some(replay) = &mut self.inline {
            return replay.batch(&mut self.batch);
        }
        let mut state = self.shared.state();
        let next = state.spare.pop().unwrap_or_default();
        state.pending.push_back(mem::replace(&mut self.batch, next));
        state.pushed += 1;
        drop(state);
        self.shared.work.notify_one();
    }
    /// Everything kept so far is recorded, and submitted where that was asked.
    pub fn flush(&mut self) {
        self.push();
        drop(self.shared.idle.wait_while(self.shared.state(), |s| s.done != s.pushed).unwrap_or_else(PoisonError::into_inner));
    }
    /// The recording thread submitted this serial, or failed.
    pub fn wait_submitted(&mut self, serial: u64) {
        let submitted = self.shared.state().submitted;
        if submitted < serial {
            self.flush();
        }
    }
    /// The first failure on the recording thread.
    pub fn failure(&self) -> vk::Result {
        self.shared.state().failure
    }
    pub fn begin(&mut self, device: vk::Device, pool: vk::CommandPool, cmd: vk::CommandBuffer) {
        self.put(Op::Begin { device, pool, cmd });
    }
    pub fn submit(&mut self, submission: Submission) {
        self.put(Op::Submit(Box::new(submission)));
        self.push(); /* worth starting now */
    }
    pub fn foreign(&mut self, work: Foreign) {
        self.put(Op::Foreign(Box::new(work)));
    }
}

/// The structures the pointers of these two reach are kept; what is chained to them (`pNext`) is not: nothing chains here.
unsafe extern "system" fn barrier(_: vk::CommandBuffer, info: *const vk::DependencyInfo) {
    // SAFETY: one thread records; the caller's structure and arrays, and no pointer in them outlives this call but `pNext`,
    // which is null.
    unsafe {
        let Some(r) = running() else { return };
        let (info, data) = (&*info, &mut r.batch.data);
        let op = Op::Barrier {
            flags: info.dependency_flags,
            memory: keep(data, info.p_memory_barriers.cast(), info.memory_barrier_count as usize),
            buffers: keep(data, info.p_buffer_memory_barriers.cast(), info.buffer_memory_barrier_count as usize),
            images: keep(data, info.p_image_memory_barriers.cast(), info.image_memory_barrier_count as usize),
        };
        r.put(op);
    }
}
unsafe extern "system" fn begin_rendering(_: vk::CommandBuffer, info: *const vk::RenderingInfo) {
    // SAFETY: as `barrier`.
    unsafe {
        let Some(r) = running() else { return };
        let data = &mut r.batch.data;
        let op = Op::Rendering {
            info: keep(data, info.cast(), 1),
            color: keep(data, (*info).p_color_attachments.cast(), (*info).color_attachment_count as usize),
            depth: keep(data, (*info).p_depth_attachment.cast(), 1),
            stencil: keep(data, (*info).p_stencil_attachment.cast(), 1),
        };
        r.put(op);
    }
}
