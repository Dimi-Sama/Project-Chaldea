//! The guest stream's executor as a whole (`vk_gl_frame.cpp` is the C++ version): opening it, the game's commands by name,
//! presenting its frames, closing it; and the driver's pipeline cache on the disk, and the notes for the log.
use super::{
    descriptors::G,
    draws::{Calls, Draws, ticks},
    gpu::{COLOR, call},
    images::{AFTER, Done, Executor, View},
    objects::Guest,
    passes::{self, Passes},
    programs::{self, Work},
    state::{self, Handler, Shared as State, commands},
    watch,
};
use crate::{
    Status,
    graphics::{publish_gpu_frame, stream::Args},
    shaders,
};
use ash::vk::{self, ImageAspectFlags as Aspect, PipelineStageFlags2 as Stage};
use std::{
    cell::{Cell, OnceCell, RefCell},
    collections::{BTreeMap, HashMap, VecDeque},
    env,
    ffi::{CStr, CString, c_char, c_void},
    fs,
    path::{Path, PathBuf},
    ptr,
    time::{Duration, Instant},
};

/* ---- what is shared with C++ (vk_gl.h) */
/// `FrameState`.
#[repr(C)]
pub struct Shared {
    frames: Option<Box<Frames>>,
    /// The GPU's milliseconds for the last frame that is done; below 0: none is.
    gpu_ms: f32,
    swap_interval: u32,
}
const _: () = assert!(size_of::<Shared>() == 16);
/// `fgo_vk_host`: the device, and what is C++ still.
#[repr(C)]
pub struct Host {
    properties: *const vk::PhysicalDeviceProperties,
    memory: *const vk::PhysicalDeviceMemoryProperties,
    allocated: *const u64,
    device: *const c_char,
    driver: *const c_char,
    /// `FGO_VK_CALL_TIMING`: ticks and calls, those of the executor last.
    ticks: *mut [u64; 5],
    calls: *mut [u64; 5],
    size: [u32; 2],
    timing: u32,
    zero: u32,
    /// Shows the default framebuffer in the window, and submits.
    present: unsafe extern "C" fn(e: *mut c_void) -> u32,
    /// Reads the times of the submissions that are done.
    collect: unsafe extern "C" fn(e: *mut c_void),
    /// Those of the submissions up to this one, together; how many there were.
    busy: unsafe extern "C" fn(e: *mut c_void, serial: u64, ns: &mut u64) -> u32,
    pump: unsafe extern "C" fn(e: *mut c_void),
    pub upscalers: *const super::upscale::Upscalers,
}

/* ---- what the frames keep */
/// Commands by the address of their name: the game's names are constants.
type Found = (*const c_char, Option<Handler>);
const RECENT: usize = 256;
struct Frames {
    /// The driver's pipelines on the disk.
    cache: RefCell<Option<PathBuf>>,
    /// How many there were at the last save, and when that was.
    saved: Cell<u64>,
    saved_at: Cell<Option<Instant>>,
    /// Frames the GPU is not done with: where their two timestamps are, and their last submission.
    pending: RefCell<VecDeque<(u32, u64)>>,
    gpu: RefCell<Vec<f32>>,
    /// The last submissions of the newest frames.
    serials: RefCell<VecDeque<u64>>,
    /// How often each reason was noted.
    reported: RefCell<BTreeMap<CString, u32>>,
    renderer: OnceCell<CString>,
    recent: [Cell<Found>; RECENT],
    known: RefCell<HashMap<*const c_char, Option<Handler>>>,
}
impl Default for Frames {
    fn default() -> Self {
        Self {
            cache: RefCell::default(),
            saved: Cell::default(),
            saved_at: Cell::default(),
            pending: RefCell::default(),
            gpu: RefCell::default(),
            serials: RefCell::default(),
            reported: RefCell::default(),
            renderer: OnceCell::new(),
            recent: [const { Cell::new((ptr::null(), None)) }; RECENT],
            known: RefCell::default(),
        }
    }
}
/// Presents whose submissions are remembered: twice this many at most.
const REMEMBERED: usize = 32;
const SAVE_EVERY: Duration = Duration::from_secs(30);
const LARGEST_CACHE: u64 = 256 << 20;

/// # Safety
/// The view of an executor, on its thread.
unsafe fn own(v: &View) -> &Frames {
    // SAFETY: the caller's; the box is made once, and stays until `forget`.
    unsafe {
        if (*v.frame).frames.is_none() {
            (*v.frame).frames = Some(Box::default());
        }
        (*v.frame).frames.as_deref().unwrap_unchecked()
    }
}
/// # Safety
/// As `own`, for the last time.
pub unsafe fn forget(v: &View) {
    // SAFETY: the caller's.
    drop(unsafe { (*v.frame).frames.take() });
}
/// The longest beginning of at most this many bytes.
fn shortened(text: &str, most: usize) -> &str {
    &text[..text.floor_char_boundary(most)]
}
impl Executor<'_> {
    fn frames(&self) -> &Frames {
        // SAFETY: `new`'s.
        unsafe { own(self.v) }
    }
    pub fn host(&self) -> &Host {
        // SAFETY: the bridge's, which lives as long as the view.
        unsafe { &*self.v.host }
    }
    /// Said a few times for each reason.
    pub fn note(&self, reason: &CStr, text: &str) {
        let count = {
            let mut reported = self.frames().reported.borrow_mut();
            match reported.get_mut(reason) {
                Some(n) => {
                    *n += 1;
                    *n
                }
                None => *reported.entry(reason.to_owned()).or_insert(1),
            }
        };
        if count <= 3 {
            let last = if count == 3 { " (last report of this kind)" } else { "" };
            self.gpu.log(1, &format!("vulkan executor [{}]{last} {}", reason.to_string_lossy(), shortened(text, 899)));
        }
    }
    /// The game's mistake, as OpenGL has it: an error is kept for it, and the command does nothing.
    pub fn mistake<T: Default>(&self, what: &CStr) -> Done<T> {
        self.note(c"gl-error", &what.to_string_lossy());
        // SAFETY: `new`'s: the executor begins with it, and nothing else is borrowed from it here.
        unsafe { state::failed(self.v.executor.cast()) }
        Ok(T::default())
    }
    /// A border colour that cannot be had.
    pub fn no_border(&self, color: [f32; 4]) {
        let [r, g, b, a] = color.map(|c| G(c.into()));
        self.note(c"border", &format!("border colour ({r}, {g}, {b}, {a}) needs VK_EXT_custom_border_color"));
    }
    /// For the report: the reasons noted, and how often.
    pub fn notes(&self) -> String {
        let notes = self.frames().reported.borrow();
        notes.iter().map(|(reason, n)| format!("\"{}\":{n}", reason.to_string_lossy())).collect::<Vec<_>>().join(",")
    }
    /// The GPU's milliseconds, frame by frame.
    pub fn frame_times(&self) -> Vec<f32> {
        self.frames().gpu.borrow().clone()
    }

    /* ---- the driver's pipelines on the disk */
    /// Where they are, by `FGO_SHADER_CACHE` (a folder kept between sessions, for the translated shaders as well) or in the
    /// run's own folder. Those of the system's driver are not with those of a driver that the launcher chose
    /// (`FGO_VK_DRIVER_ID`): switching drivers touches no other driver's.
    fn cache_file(&self) -> Option<PathBuf> {
        // SAFETY: the device's, and a C string of the executor's.
        let (p, folder) = unsafe { (&*self.host().properties, CStr::from_ptr(self.watched().directory)) };
        let named = env::var_os("FGO_SHADER_CACHE").filter(|v| !v.is_empty()).map(PathBuf::from);
        let folder = folder.to_string_lossy();
        let mut folder = named.or_else(|| (!folder.is_empty()).then(|| PathBuf::from(format!("{folder}/cache"))))?;
        _ = fs::create_dir(&folder);
        shaders::cache::set_directory(&format!("{}/spirv", folder.display()));
        let driver = env::var("FGO_VK_DRIVER_ID").unwrap_or_default();
        if !driver.is_empty() && driver != "system" {
            let kept = |c: u8| if c.is_ascii_alphanumeric() || b"-_.".contains(&c) { c as char } else { '_' };
            let name: String = driver.bytes().take(48).map(kept).collect();
            let build: String = p.pipeline_cache_uuid[..8].iter().map(|b| format!("{b:02x}")).collect();
            for part in ["drivers", &format!("{name}-{build}")] {
                folder.push(part);
                _ = fs::create_dir(&folder);
            }
        }
        Some(folder.join("vulkan-pipelines.bin"))
    }
    fn load_cache(&self) -> vk::PipelineCache {
        let file = self.cache_file();
        let small = |f: &PathBuf| fs::metadata(f).is_ok_and(|m| m.len() < LARGEST_CACHE);
        let mut data = file.as_ref().filter(|f| small(f)).and_then(|f| fs::read(f).ok()).unwrap_or_default();
        self.frames().cache.replace(file);
        // SAFETY: the device's.
        if !data.is_empty() && !made_by(unsafe { &*self.host().properties }, &data) {
            let text = "vulkan pipeline cache: the saved data belongs to another driver or device; not loaded (a new one is saved at exit)";
            self.gpu.log(1, text);
            data.clear();
        }
        let (gpu, mut cache) = (&self.gpu, vk::PipelineCache::null());
        let mut make = |data: &[u8]| {
            let mut info = vk::PipelineCacheCreateInfo::default().initial_data(data);
            if data.is_empty() {
                info.p_initial_data = ptr::null();
            }
            call!(gpu.CreatePipelineCache(gpu.device, &info, ptr::null(), &mut cache)) == vk::Result::SUCCESS
        };
        if !make(&data) && !data.is_empty() {
            make(&[]);
        }
        cache
    }
    /// At the end, and while playing: a game the system ends never gets to its end, and would compile the same pipelines in
    /// every session.
    fn save_cache(&self) {
        let (gpu, frames, (cache, count)) = (&self.gpu, self.frames(), self.made());
        let file = frames.cache.borrow();
        let Some(file) = file.as_ref().filter(|_| cache != vk::PipelineCache::null()) else { return };
        let mut bytes = 0usize;
        if call!(gpu.GetPipelineCacheData(gpu.device, cache, &mut bytes, ptr::null_mut())) != vk::Result::SUCCESS || bytes == 0 {
            return;
        }
        let mut data = vec![0u8; bytes];
        let got = call!(gpu.GetPipelineCacheData(gpu.device, cache, &mut bytes, data.as_mut_ptr().cast()));
        if got == vk::Result::SUCCESS && bytes >= HEADER {
            replace(file, &data[..bytes.min(data.len())]);
        }
        frames.saved.set(count);
    }
    /// The driver's cache, and how many pipelines were made.
    fn made(&self) -> (vk::PipelineCache, u64) {
        // SAFETY: the executor's, on its thread.
        unsafe { (*self.v.programs).made() }
    }
    fn watched(&self) -> &watch::Shared {
        // SAFETY: as above; nothing changes it while this is looked at.
        unsafe { &*self.v.watching }
    }
}
/// `VkPipelineCacheHeaderVersionOne`: its size, a version, the vendor, the device and the driver's own number.
const HEADER: usize = 32;
/// Data of another driver, build or device is not offered to this one: it may ignore it, but not every driver does so safely.
fn made_by(p: &vk::PhysicalDeviceProperties, data: &[u8]) -> bool {
    let Some(header) = data.first_chunk::<HEADER>() else { return false };
    let word = |n: usize| u32::from_le_bytes([header[n * 4], header[n * 4 + 1], header[n * 4 + 2], header[n * 4 + 3]]);
    word(0) >= HEADER as u32 && word(1) == 1 && word(2) == p.vendor_id && word(3) == p.device_id && header[16..] == p.pipeline_cache_uuid
}
/// All of it, or what there was before.
fn replace(file: &Path, data: &[u8]) {
    let mut other = file.as_os_str().to_owned();
    other.push(".tmp");
    if fs::write(&other, data).and_then(|()| fs::rename(&other, file)).is_err() {
        _ = fs::remove_file(&other);
    }
}

/* ---- opening and closing */
/// False: what was made is gone again.
///
/// # Safety
/// An executor that is being opened (`CallState`), with its view, on its thread.
pub unsafe fn open(e: *mut state::Shared) -> bool {
    // SAFETY: the caller's; each part is opened once, and closed below or by `close`.
    unsafe {
        let v = state::view(e);
        let x = Executor::new(v);
        let host = x.host();
        (*v.programs).set_cache(x.load_cache());
        Draws::open(v.drawing);
        Work::init(v);
        watch::open(v, host.timing != 0);
        if !Guest::init(v, host.size) || !Passes::open(v) {
            Work::shutdown(v);
            Draws::close(v);
            Guest::shutdown(v);
            Passes::close(v);
            watch::close(v);
            x.gpu.destroy_pipeline_cache(x.made().0);
            x.gpu.log(3, "vulkan executor: initialisation failed");
            return false;
        }
        Calls::new(e).first_frame();
    }
    true
}
/// # Safety
/// An open executor (`CallState`), on its thread.
pub unsafe fn close(e: *mut state::Shared) {
    // SAFETY: the caller's; nothing is used after it was closed.
    unsafe {
        let v = state::view(e);
        let x = Executor::new(v);
        {
            let c = Calls::new(e);
            c.cmd();
            c.end_pass(None);
            _ = x.gpu.submit();
            x.gpu.idle();
            x.gpu.poll();
            c.report();
            c.close_stage();
            c.c.each_program(|p| Draws::forget(v, p, false));
            Work::shutdown(v);
            c.c.forget_program(None);
        }
        x.gpu.drain();
        /* descriptor sets before what they refer to: the pools of the frames, then the bindless one, then the views, the
         * images and the samplers */
        Draws::close(v);
        Guest::shutdown(v);
        Passes::close(v);
        watch::close(v);
        x.gpu.drain();
        let (cache, pipelines) = x.made();
        x.save_cache();
        x.gpu.destroy_pipeline_cache(cache);
        let [calls, draws, presents] = x.stats(|s| [s.calls, s.draws, s.presents]);
        x.gpu.log(0, &format!("guest stream closed: {calls} calls, {draws} draws, {presents} presents, {pipelines} pipelines"));
    }
}

impl Calls<'_> {
    fn first_frame(&self) {
        let (gpu, cmd) = (&self.x.gpu, self.cmd());
        let (color, depth, width, height) = self.objects(|o| (o.color, o.depth, o.width, o.height));
        /* OpenGL leaves it undefined: black is one outcome */
        let (black, far) = (vk::ClearColorValue::default(), vk::ClearDepthStencilValue { depth: 1.0, stencil: 0 });
        let depths = vk::ImageSubresourceRange { aspect_mask: Aspect::DEPTH | Aspect::STENCIL, ..COLOR };
        // SAFETY: the default framebuffer's, for as long as the executor lives.
        let (color, depth) = unsafe { ((*color).image, (*depth).image) };
        call!(gpu.CmdClearColorImage(cmd, color, vk::ImageLayout::GENERAL, &black, 1, &COLOR));
        call!(gpu.CmdClearDepthStencilImage(cmd, depth, vk::ImageLayout::GENERAL, &far, 1, &depths));
        gpu.barrier(AFTER[0], AFTER[1]);
        // SAFETY: the device's names.
        let [device, driver] = unsafe { [self.x.host().device, self.x.host().driver].map(|s| CStr::from_ptr(s).to_string_lossy()) };
        gpu.log(0, &format!("guest stream: Vulkan executor on {device} ({driver}); default framebuffer {width}x{height}"));
    }

    /* ---- commands */
    /// One of the game's commands.
    ///
    /// # Safety
    /// What the game gave with it is there, and `name` is always this command's.
    pub unsafe fn command_named(&self, e: *mut state::Shared, name: *const c_char, a: &Args, r: &mut u64) -> Status {
        let frames = self.x.frames();
        let at = (name.addr() >> 4 ^ name.addr() >> 12) % RECENT;
        let (known, mut handler) = frames.recent[at].get();
        if known != name {
            handler = *frames.known.borrow_mut().entry(name).or_insert_with(|| {
                // SAFETY: the caller's: a C string.
                let name = unsafe { CStr::from_ptr(name) }.to_str().ok()?;
                command(name).or_else(|| super::draws::command(name)).or_else(|| passes::command(name)).or_else(|| state::command(name))
            });
            frames.recent[at].set((name, handler));
        }
        self.x.stats(|s| s.calls += 1);
        // SAFETY: as above.
        let text = || unsafe { CStr::from_ptr(name) };
        let Some(handler) = handler else {
            self.x.stats(|s| s.unavailable += 1);
            self.x.note(c"unknown", &format!("guest command {} has no Vulkan handler", text().to_string_lossy()));
            return Status::Unavailable;
        };
        *r = 0;
        if self.watch() & watch::TEXT != 0 {
            self.command(&text().to_string_lossy(), a);
        }
        let host = self.x.host();
        let timed = (host.timing != 0).then(|| {
            let from = ticks();
            self.timed(text());
            from
        });
        // SAFETY: the caller's.
        let status = unsafe { handler(e, a, r) };
        if let Some(from) = timed {
            // SAFETY: the renderer's numbers, on its thread.
            unsafe {
                (*host.ticks)[4] += ticks().wrapping_sub(from);
                (*host.calls)[4] += 1;
            }
        }
        match status {
            Status::Ok => {}
            Status::Unavailable => self.x.stats(|s| s.unavailable += 1),
            _ => self.x.stats(|s| s.errors += 1),
        }
        status
    }
    fn link(&self, name: u32) -> Done {
        let p = self.c.programs().program(name);
        if p.is_null() {
            return self.x.mistake(c"link of an unknown program");
        }
        if self.state(|s| s.program) == name {
            self.end_pass(None);
        }
        // SAFETY: a program that lives, and the executor on its thread.
        unsafe {
            Draws::forget(self.x.v, p, true);
            if self.state(|s| s.program) == name || !self.c.work().link_later(p) {
                self.c.work().link(p);
            }
            if (*p).linked {
                self.stage_linked(p);
            }
        }
        Ok(())
    }
    fn delete_program(&self, name: u32) -> Done {
        let p = self.c.programs().program(name);
        if !p.is_null() {
            self.c.forget_program(Some(name));
            // SAFETY: as above.
            unsafe { Draws::forget(self.x.v, p, false) }
            self.c.work().delete(name);
            self.c.unuse(name);
        }
        Ok(())
    }
    /// The game's own temporal stage draws and copies this way, where a better one may take its place.
    fn game_arrays(&self, mode: u32, first: i32, count: u32, instances: u32) -> Done {
        if count == 0 || instances == 0 {
            return Ok(());
        }
        let other = self.stage().and_then(|stage| self.upscale_arrays(stage, mode, first, count, instances));
        other.unwrap_or_else(|| self.arrays(mode, first, count, instances))
    }
    /// # Safety
    /// Room for what is asked.
    unsafe fn integers(&self, what: u32, out: *mut i32) -> Done {
        if out.is_null() {
            return self.x.mistake(c"glGetIntegerv output");
        }
        // SAFETY: the device's.
        let most = unsafe { &(*self.x.host().properties).limits };
        let value = match what {
            /* the alignment of uniform buffers: what the original driver said, a multiple of any device's */
            0x8A34 => 256,
            0x90DF => most.min_storage_buffer_offset_alignment.max(16) as i32,
            0x0D33 => most.max_image_dimension2_d as i32,
            /* the largest uniform block */
            0x8A30 => most.max_uniform_buffer_range.min(65536) as i32,
            /* units of a stage and of all, attributes */
            0x8872 | 0x8B4D => 32,
            0x8869 => 16,
            /* the version */
            0x821B => 4,
            0x821C => 5,
            /* colour attachments, draw buffers */
            0x8CDF | 0x8824 => 8,
            0x84FF => most.max_sampler_anisotropy as i32,
            0x8CA6 => self.state(|s| s.draw_framebuffer) as i32,
            0x8CAA => self.state(|s| s.read_framebuffer) as i32,
            0x8B8D => self.state(|s| s.program) as i32,
            0x0BA2 => {
                // SAFETY: the caller's: four numbers.
                unsafe { out.cast::<[i32; 4]>().write_unaligned(self.state(|s| s.viewport)) }
                return Ok(());
            }
            /* NVX_gpu_memory_info, in KiB: the game sizes its budgets from it. In all, then what is free. */
            0x9047..=0x9049 => {
                let (all, free) = self.video_memory();
                (if what == 0x9049 { free } else { all } / 1024).min(i32::MAX as u64) as i32
            }
            /* evictions: this device has none */
            0x904A | 0x904B => 0,
            _ => return self.refuse(c"get-integer", &format!("glGetIntegerv 0x{what:x}")),
        };
        // SAFETY: the caller's.
        unsafe { out.write_unaligned(value) }
        Ok(())
    }
    /// The device's largest memory of its own, and what is free of it.
    fn video_memory(&self) -> (u64, u64) {
        let (gpu, host) = (&self.x.gpu, self.x.host());
        // SAFETY: the device's.
        let (memory, allocated) = unsafe { (&*host.memory, *host.allocated) };
        let heaps = memory.memory_heaps.iter().take(memory.memory_heap_count as usize).enumerate();
        let own = heaps.filter(|(_, h)| h.flags.contains(vk::MemoryHeapFlags::DEVICE_LOCAL) && h.size > 0);
        let Some((n, size)) = own.map(|(n, h)| (n, h.size)).reduce(|a, b| if b.1 > a.1 { b } else { a }) else { return (0, 0) };
        if self.x.v.can & programs::MEMORY_BUDGET == 0 {
            return (size, size.saturating_sub(allocated));
        }
        let mut budget = vk::PhysicalDeviceMemoryBudgetPropertiesEXT::default();
        let mut all = vk::PhysicalDeviceMemoryProperties2::default().push_next(&mut budget);
        call!(gpu.GetPhysicalDeviceMemoryProperties2(self.x.v.physical, &mut all));
        (size, budget.heap_budget[n].saturating_sub(budget.heap_usage[n]))
    }
    fn string(&self, what: u32, r: &mut u64) -> Done {
        let text: &CStr = match what {
            0x1F00 => c"FGO Arcade Portable",
            0x1F01 => self.x.frames().renderer.get_or_init(|| {
                // SAFETY: the device's name.
                let device = unsafe { CStr::from_ptr(self.x.host().device) }.to_string_lossy();
                CString::new(format!("Vulkan executor on {device}")).unwrap_or_default()
            }),
            0x1F02 => c"4.5.0 FGO Arcade Portable (Vulkan)",
            0x8B8C => c"4.50",
            _ => return self.refuse(c"get-string", &format!("glGetString 0x{what:x}")),
        };
        *r = text.as_ptr().expose_provenance() as u64;
        Ok(())
    }
    /// The runtime paces the presents, and the way to present is the backend's: the number is only kept.
    fn swap_interval(&self) -> &Cell<u32> {
        // SAFETY: the executor's, on its thread; nothing else borrows it.
        unsafe { Cell::from_mut(&mut (*self.x.v.frame).swap_interval) }
    }

    /* ---- presentation */
    pub fn present(&self) -> Done {
        let (x, gpu, frames, host) = (&self.x, &self.x.gpu, self.x.frames(), self.x.host());
        let e = x.v.executor;
        self.cmd();
        self.end_pass(Some(c"present"));
        let n = self.presents() + 1;
        self.frame(n);
        if let Some((pool, slot)) = self.frame_stamps() {
            gpu.timestamp(self.cmd(), Stage::BOTTOM_OF_PIPE, pool, 2 * slot + 1);
        }
        // SAFETY: the executor, on its thread, with nothing borrowed; here and below.
        Status::check(unsafe { (host.present)(e) })?;
        // SAFETY: the device's, on its thread.
        let submitted = unsafe { *x.v.submitted };
        if let Some((_, slot)) = self.frame_stamps() {
            frames.pending.borrow_mut().push_back((slot, submitted));
        }
        self.frame_submitted(n);
        self.stage_over();
        self.next_frame();
        self.count_present();
        x.stats(|s| s.presents += 1);
        frames.serials.borrow_mut().push_back(submitted);
        if x.made().1 > frames.saved.get() && frames.saved_at.get().is_none_or(|at| at.elapsed() >= SAVE_EVERY) {
            /* the first ones are the game's beginning */
            if frames.saved_at.replace(Some(Instant::now())).is_some() {
                x.save_cache();
            }
        }
        self.frame_presented();
        // SAFETY: the executor's view, on its thread.
        unsafe { Draws::turn(x.v) }?;
        /* at most two frames wait for the GPU, or what is seen would be late */
        let older = {
            let mut serials = frames.serials.borrow_mut();
            let older = serials.len().checked_sub(3).map(|n| serials[n]);
            if serials.len() > 2 * REMEMBERED {
                serials.drain(..REMEMBERED);
            }
            older
        };
        if older.is_some_and(|serial| serial > gpu.completed() && gpu.wait_for(serial).is_err()) {
            return Err(Status::DriverError);
        }
        gpu.poll();
        // SAFETY: as above.
        unsafe { (host.collect)(e) }
        self.times_of_frames();
        self.frame_over();
        self.drawing(|d| d.frame_draws = 0);
        // SAFETY: as above.
        unsafe { (host.pump)(e) }
        Ok(())
    }
    /// The frames that are done, for the resolution that follows them: from the first command to the last, and what the GPU
    /// did in between, which is the sum of the frame's submissions.
    fn times_of_frames(&self) {
        let (gpu, frames, host) = (&self.x.gpu, self.x.frames(), self.x.host());
        let next = || {
            let mut pending = frames.pending.borrow_mut();
            if pending.front()?.1 <= gpu.completed() { pending.pop_front() } else { None }
        };
        while let Some((slot, serial)) = next() {
            let mut ns = 0;
            // SAFETY: the executor, on its thread.
            let submissions = unsafe { (host.busy)(self.x.v.executor, serial, &mut ns) };
            let Some([from, to]) = gpu.timestamps(self.frame_pool(), 2 * slot).ok().filter(|[from, to]| to >= from) else { continue };
            let span = ((to - from) as f64 * f64::from(gpu.timestamp_period) / 1e6) as f32;
            let busy = if submissions != 0 { (ns as f64 / 1e6) as f32 } else { -1.0 };
            frames.gpu.borrow_mut().push(span);
            // SAFETY: as above.
            unsafe { (*self.x.v.frame).gpu_ms = span }
            publish_gpu_frame(if busy > 0.0 && busy <= span * 1.05 { busy } else { span }, span);
        }
    }
    /// Presents the GPU is done with.
    pub fn completed_presents(&self) -> u64 {
        self.x.gpu.poll();
        let (done, all) = (self.x.gpu.completed(), self.presents());
        let serials = self.x.frames().serials.borrow();
        /* one that is not remembered is older, and done */
        serials.iter().position(|s| *s > done).map_or(all, |n| all - serials.len() as u64 + n as u64)
    }
}

commands! { State:
    glLinkProgram = |c, a, _r| c.link(a.u(0));
    glDeleteProgram = |c, a, _r| c.delete_program(a.u(0));
    glDrawArrays = |c, a, _r| c.game_arrays(a.u(0), a.int(1), a.u(2), 1);
    glDrawArraysInstanced = |c, a, _r| c.game_arrays(a.u(0), a.int(1), a.u(2), a.u(3));
    glGetIntegerv = |c, a, _r| c.integers(a.u(0), a.at(1));
    glGetString = |c, a, r| c.string(a.u(0), r);
    wglSwapIntervalEXT = |c, a, r| {
        c.swap_interval().set(a.u(0));
        *r = 1;
        Ok(())
    };
    wglGetSwapIntervalEXT = |c, _a, r| {
        *r = c.swap_interval().get().into();
        Ok(())
    };
}
