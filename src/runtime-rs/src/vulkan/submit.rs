//! Command buffers and their submission (`vk_submit.cpp` is the C++ version).
//!
//! A few command buffers take turns. One is open at most: the first command opens it, and it will signal the next `serial`
//! on the device's timeline. What the GPU still uses is known by the serial of the last work that uses it: `completed` is
//! the last one that is done, and what was put off until then (`defer`) is done when `poll` sees it.
//!
//! Each command buffer writes two timestamps, first and last. These spans, without the time between submissions, are what
//! the dynamic resolution takes for the GPU's load.
use super::{
    funcs::Funcs,
    recorder::{self, Recorder, Submission},
    ring::Ring,
};
use crate::{Status, engine::Diagnostics};
use ash::vk;
use std::{
    ffi::{CString, c_void},
    mem, ptr,
    time::Instant,
};

const CONTEXTS: usize = 8;
/// More spans than this were not asked for: the older half goes.
const ENOUGH: usize = 256;

/// `Submissions::Context` of `vk_internal.h`.
#[repr(C)]
#[derive(Clone, Copy)]
struct Context {
    pool: vk::CommandPool,
    cmd: vk::CommandBuffer,
    /// What its last use signals.
    serial: u64,
    /// The same until its timestamps are read; 0 when there are none.
    timed: u64,
}
/// `Submissions::Span`: what a submission took of the GPU.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Span {
    serial: u64,
    ns: u64,
}
/// `Submissions` of `vk_internal.h`: C++ reads it.
#[repr(C)]
pub struct Submissions {
    timeline: vk::Semaphore,
    /// The last one submitted.
    serial: u64,
    completed: u64,
    contexts: [Context; CONTEXTS],
    count: u32,
    next: u32,
    /// Null when none is open.
    open_cmd: vk::CommandBuffer,
    open_serial: u64,
    open: u32,
    /// The open one has its first timestamp.
    timing: u32,
    timestamps: vk::QueryPool,
    /// In the order of their serials.
    spans: [Span; ENOUGH + CONTEXTS],
    span_count: u32,
    zero: u32,
    submitted: u64,
    waits: u64,
    wait_ns: u64,
    #[expect(clippy::box_collection, reason = "one pointer for C++")]
    deferred: Option<Box<Vec<Deferred>>>,
}
const _: () = assert!(size_of::<Submissions>() == 24 + 32 * CONTEXTS + 8 + 24 + 8 + 16 * (ENOUGH + CONTEXTS) + 8 + 24 + 8);

/// Something of C++ to do once this serial is complete.
pub struct Deferred {
    pub serial: u64,
    /// Does it, and gives `user` back.
    pub run: unsafe extern "C" fn(user: *mut c_void),
    pub user: *mut c_void,
}
impl Deferred {
    fn run(self) {
        // SAFETY: what `defer` was given, once.
        unsafe { (self.run)(self.user) }
    }
}
impl Submissions {
    /// Takes out what can be done now.
    fn ready(&mut self) -> Vec<Deferred> {
        let completed = self.completed;
        self.deferred.as_mut().map_or(Vec::new(), |list| list.extract_if(.., |d| d.serial <= completed).collect())
    }
    fn context(&mut self, at: u32) -> &mut Context {
        &mut self.contexts[at as usize % CONTEXTS]
    }
    fn keep(&mut self, span: Span) {
        let count = self.span_count as usize;
        let at = self.spans[..count].partition_point(|s| s.serial <= span.serial);
        self.spans.copy_within(at..count, at + 1);
        self.spans[at] = span;
        self.span_count += 1;
    }
    /// Forgets the first ones.
    fn forget(&mut self, spans: usize) {
        self.spans.copy_within(spans..self.span_count as usize, 0);
        self.span_count -= spans as u32;
    }
    /// How many submissions up to this serial have a span, and their sum; they are forgotten.
    pub fn take(&mut self, serial: u64) -> (u32, u64) {
        let spans = &self.spans[..self.span_count as usize];
        let spans = &spans[..spans.iter().take_while(|s| s.serial <= serial).count()];
        let (count, ns) = (spans.len(), spans.iter().map(|s| s.ns).sum());
        self.forget(count);
        (count as u32, ns)
    }
}

/// Logs what the driver refused.
pub fn refused(log: &dyn Fn(u32, &str), result: vk::Result, what: &str) -> Status {
    log(2, &format!("Vulkan {what} failed: VkResult {}", result.as_raw()));
    let memory = [vk::Result::ERROR_OUT_OF_DEVICE_MEMORY, vk::Result::ERROR_OUT_OF_HOST_MEMORY].contains(&result);
    if memory { Status::Unavailable } else { Status::DriverError }
}

/// `fgo_vk_queue` of `vk_backend_rust.cpp`: the parts of the device used here.
#[repr(C)]
pub struct View {
    state: *mut Submissions,
    funcs: *const Funcs,
    device: vk::Device,
    queue: vk::Queue,
    /// Null when the device's own thread records.
    recorder: *mut Recorder,
    ring: *mut Ring,
    log: Diagnostics,
    timestamp_period: f32,
    family: u32,
}
/// Calls into C++ (`Deferred`) come back here, so nothing of the state is borrowed during one.
pub struct Queue<'a> {
    v: &'a View,
}
type Done<T = ()> = Result<T, Status>;

impl<'a> Queue<'a> {
    /// # Safety
    /// The parts of a live device, on its thread.
    pub unsafe fn new(v: &'a View) -> Self {
        Self { v }
    }
    /// `f` calls nothing of the backend.
    fn with<T>(&self, f: impl FnOnce(&mut Submissions) -> T) -> T {
        // SAFETY: the device's state, used by one thread at a time; no borrow is alive, as said at `Queue`.
        f(unsafe { &mut *self.v.state })
    }
    /// None when the device's own thread records.
    fn recorder<T>(&self, f: impl FnOnce(&mut Recorder) -> T) -> Option<T> {
        // SAFETY: as above.
        unsafe { self.v.recorder.as_mut() }.map(f)
    }
    fn funcs(&self) -> &Funcs {
        // SAFETY: the device's table.
        unsafe { &*self.v.funcs }
    }
    fn log(&self, severity: u32, message: &str) {
        let text = CString::new(message).unwrap_or_default();
        if let Some(write) = self.v.log.write {
            // SAFETY: the callback that came with `user`.
            unsafe { write(self.v.log.user, severity, text.as_ptr()) }
        }
    }
    fn check(&self, result: vk::Result, what: &str) -> Done {
        if result == vk::Result::SUCCESS {
            return Ok(());
        }
        Err(refused(&|severity, text| self.log(severity, text), result, what))
    }

    /// Learns what is complete, and does what waited for it.
    pub fn poll(&self) {
        let (mut value, timeline) = (0, self.with(|s| s.timeline));
        // SAFETY: the device's timeline.
        let result = self.funcs().GetSemaphoreCounterValue.map(|f| unsafe { f(self.v.device, timeline, &mut value) });
        let ready = self.with(|s| {
            if result == Some(vk::Result::SUCCESS) {
                s.completed = s.completed.max(value);
            }
            s.ready()
        });
        ready.into_iter().for_each(Deferred::run);
    }
    /// Until this serial is complete; false when it took longer than `timeout` nanoseconds.
    pub fn wait(&self, serial: u64, timeout: u64) -> Done<bool> {
        if serial <= self.with(|s| s.completed) {
            return Ok(true);
        }
        /* a serial is waited for only once its work was submitted */
        self.recorder(|r| r.wait_submitted(serial));
        self.poll();
        let (completed, timeline) = self.with(|s| (s.completed, s.timeline));
        if serial <= completed {
            return Ok(true);
        }
        let info = vk::SemaphoreWaitInfo::default().semaphores(std::slice::from_ref(&timeline)).values(std::slice::from_ref(&serial));
        let start = Instant::now();
        let wait = self.funcs().WaitSemaphores.ok_or(Status::DriverError)?;
        // SAFETY: the device's timeline; the structure is here.
        let result = unsafe { wait(self.v.device, &info, timeout) };
        self.with(|s| {
            s.waits += 1;
            s.wait_ns += start.elapsed().as_nanos() as u64;
        });
        if result == vk::Result::TIMEOUT {
            return Ok(false);
        }
        self.check(result, "vkWaitSemaphores")?;
        self.poll();
        Ok(true)
    }

    /// Reads the timestamps of what is complete.
    pub fn collect(&self) {
        self.with(|s| self.collect_from(s));
    }
    fn collect_from(&self, s: &mut Submissions) {
        let Some(read) = self.funcs().GetQueryPoolResults.filter(|_| s.timestamps != vk::QueryPool::null()) else { return };
        for i in 0..s.count {
            let (serial, completed) = (s.context(i).timed, s.completed);
            if serial == 0 || serial > completed {
                continue;
            }
            s.context(i).timed = 0;
            let mut t = [0_u64; 2];
            // SAFETY: the context's two queries, and room for them.
            let result = unsafe { read(self.v.device, s.timestamps, 2 * i, 2, size_of_val(&t), t.as_mut_ptr().cast(), 8, vk::QueryResultFlags::TYPE_64) };
            if result == vk::Result::SUCCESS && t[1] >= t[0] {
                s.keep(Span { serial, ns: ((t[1] - t[0]) as f64 * f64::from(self.v.timestamp_period)) as u64 });
            }
        }
        if s.span_count as usize > ENOUGH {
            s.forget(ENOUGH / 2);
        }
    }
    /// Writes one of the open context's timestamps.
    fn stamp(&self, s: &Submissions, stage: vk::PipelineStageFlags2, query: u32) {
        if let Some(write) = self.funcs().CmdWriteTimestamp2 {
            // SAFETY: the open command buffer, and a query of its own.
            unsafe { write(s.open_cmd, stage, s.timestamps, query) }
        }
    }

    /// Opens the next command buffer; none is open.
    pub fn open(&self) -> Done<vk::CommandBuffer> {
        let (at, busy) = self.with(|s| {
            let at = s.next;
            s.next = (at + 1) % s.count.max(1);
            (at, Some(s.context(at).serial).filter(|&serial| serial > s.completed))
        });
        if let Some(serial) = busy {
            self.wait(serial, u64::MAX)?;
        }
        let Context { pool, cmd, .. } = self.with(|s| *s.context(at));
        if self.recorder(|r| r.begin(self.v.device, pool, cmd)).is_none() {
            recorder::begin(self.funcs(), self.v.device, pool, cmd).map_err(|_| Status::DriverError)?;
        }
        self.with(|s| {
            let serial = s.serial + 1;
            s.context(at).serial = serial;
            (s.open_cmd, s.open_serial, s.open) = (cmd, serial, at);
            if s.timestamps == vk::QueryPool::null() {
                return;
            }
            /* its last use is complete: its timestamps are read before they are written again */
            if s.context(at).timed != 0 {
                self.collect_from(s);
            }
            s.context(at).timed = 0;
            if let Some(reset) = self.funcs().ResetQueryPool {
                // SAFETY: the GPU is done with these two.
                unsafe { reset(self.v.device, s.timestamps, 2 * at, 2) }
            }
            self.stamp(s, vk::PipelineStageFlags2::TOP_OF_PIPE, 2 * at);
            s.timing = 1;
        });
        Ok(cmd)
    }
    /// Closes the open command buffer and submits it, after and before these semaphores (or null).
    pub fn submit(&self, wait: vk::Semaphore, signal: vk::Semaphore) -> Done {
        let submission = self.with(|s| {
            if s.timing != 0 {
                self.stamp(s, vk::PipelineStageFlags2::BOTTOM_OF_PIPE, 2 * s.open + 1);
                s.context(s.open).timed = s.open_serial;
                s.timing = 0;
            }
            Submission { cmd: s.open_cmd, serial: s.open_serial, queue: self.v.queue, timeline: s.timeline, wait, signal }
        });
        let serial = submission.serial;
        if let Some(failure) = self.recorder(|r| r.failure()) {
            self.check(failure, "recording thread")?;
            self.recorder(|r| r.submit(submission));
            self.with(|s| s.open_cmd = vk::CommandBuffer::null());
        } else {
            self.check(recorder::end(self.funcs(), &submission), "vkEndCommandBuffer")?;
            self.with(|s| s.open_cmd = vk::CommandBuffer::null());
            self.check(recorder::send(self.funcs(), &submission), "vkQueueSubmit2")?;
        }
        self.with(|s| {
            s.serial = serial;
            s.submitted += 1;
        });
        // SAFETY: the device's ring, as at `with`.
        unsafe { &mut *self.v.ring }.read_by(serial);
        Ok(())
    }

    /// Once everything recorded so far is complete.
    pub fn defer(&self, run: unsafe extern "C" fn(*mut c_void), user: *mut c_void) {
        self.with(|s| {
            let serial = if s.open_cmd == vk::CommandBuffer::null() { s.serial + 1 } else { s.open_serial };
            s.deferred.get_or_insert_default().push(Deferred { serial, run, user });
        });
    }
    pub fn deferred(&self) -> usize {
        self.with(|s| s.deferred.as_ref().map_or(0, |d| d.len()))
    }
    /// The device is idle: does all of it, and what that puts off in turn.
    pub fn run_deferred(&self) {
        while let Some(list) = self.with(|s| s.deferred.take()) {
            list.into_iter().for_each(Deferred::run);
        }
    }

    pub fn start(&self) -> Done {
        let f = self.funcs();
        let missing = vk::Result::ERROR_INITIALIZATION_FAILED;
        let mut kind = vk::SemaphoreTypeCreateInfo::default().semaphore_type(vk::SemaphoreType::TIMELINE);
        let info = vk::SemaphoreCreateInfo::default().push_next(&mut kind);
        // SAFETY: the device, the structures here, and the state's own places; likewise below.
        let made = self.with(|s| f.CreateSemaphore.map_or(missing, |f| unsafe { f(self.v.device, &info, ptr::null(), &mut s.timeline) }));
        self.check(made, "timeline semaphore")?;
        for at in 0..CONTEXTS as u32 {
            let info = vk::CommandPoolCreateInfo::default().flags(vk::CommandPoolCreateFlags::TRANSIENT).queue_family_index(self.v.family);
            // SAFETY: as above.
            let made = self.with(|s| f.CreateCommandPool.map_or(missing, |f| unsafe { f(self.v.device, &info, ptr::null(), &mut s.context(at).pool) }));
            self.check(made, "command pool")?;
            self.with(|s| s.count = at + 1);
            let info = vk::CommandBufferAllocateInfo::default().command_pool(self.with(|s| s.context(at).pool)).command_buffer_count(1);
            // SAFETY: as above.
            let made = self.with(|s| f.AllocateCommandBuffers.map_or(missing, |f| unsafe { f(self.v.device, &info, &mut s.context(at).cmd) }));
            self.check(made, "command buffer")?;
        }
        let queries = 2 * CONTEXTS as u32;
        let info = vk::QueryPoolCreateInfo::default().query_type(vk::QueryType::TIMESTAMP).query_count(queries);
        let mut pool = vk::QueryPool::null();
        // SAFETY: as above.
        if f.CreateQueryPool.map_or(missing, |f| unsafe { f(self.v.device, &info, ptr::null(), &mut pool) }) != vk::Result::SUCCESS {
            self.log(1, "Vulkan: no GPU busy timestamps (query pool refused); the portable dynamic resolution holds its scale");
            return Ok(());
        }
        if let Some(reset) = f.ResetQueryPool {
            // SAFETY: just made.
            unsafe { reset(self.v.device, pool, 0, queries) }
        }
        self.with(|s| s.timestamps = pool);
        Ok(())
    }
    /// The device is idle.
    pub fn release(&self) {
        let (f, device) = (self.funcs(), self.v.device);
        self.with(|s| {
            for c in &mut s.contexts[..s.count as usize] {
                let pool = mem::take(&mut c.pool);
                if let Some(destroy) = f.DestroyCommandPool.filter(|_| pool != vk::CommandPool::null()) {
                    // SAFETY: the device's own, unused, once; likewise below.
                    unsafe { destroy(device, pool, ptr::null()) }
                }
            }
            s.count = 0;
            let (pool, timeline) = (mem::take(&mut s.timestamps), mem::take(&mut s.timeline));
            if let Some(destroy) = f.DestroyQueryPool.filter(|_| pool != vk::QueryPool::null()) {
                // SAFETY: as above.
                unsafe { destroy(device, pool, ptr::null()) }
            }
            if let Some(destroy) = f.DestroySemaphore.filter(|_| timeline != vk::Semaphore::null()) {
                // SAFETY: as above.
                unsafe { destroy(device, timeline, ptr::null()) }
            }
        });
    }
}
