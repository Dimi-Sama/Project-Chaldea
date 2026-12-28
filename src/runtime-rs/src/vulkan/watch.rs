//! What looks at the game's frames (`vk_gl_watch.cpp` is the C++ version): a table of the passes or of the draws, dumps of
//! whole frames, pictures of what is presented, and the report of the run. Each is off unless the environment asks for it,
//! and none changes what the game draws, but `FGO_VK_DIAG`, which is meant to.
use super::{
    descriptors::G,
    draws::{Calls, Drawn, ticks},
    gpu::{Buffer, Gpu, call},
    images::{self, AFTER, BEFORE, Executor, Texture},
    passes::{Attached, Begin},
    picture,
    programs::{self, ProgramState},
};
use crate::graphics::stream::Args;
use ash::vk::{self, AccessFlags2 as Access, Format as F, ImageAspectFlags as Aspect, MemoryPropertyFlags as Property, PipelineStageFlags2 as Stage};
use std::{
    cell::{Cell, RefCell},
    collections::{BTreeMap, HashMap, HashSet},
    env,
    ffi::{CStr, CString, c_char, c_void},
    fmt::Write as _,
    fs::{self, File},
    io::Write as _,
    path::Path,
    ptr, slice,
    time::Instant,
};

/* ---- what is shared with C++ (vk_gl.h) */
/// `WatchState`.
#[repr(C)]
pub struct Shared {
    watch: Option<Box<Watch>>,
    /// Frames presented so far.
    presents: u64,
    /// The run's folder; empty: nothing is written.
    pub directory: *const c_char,
    /// The game's temporal stage, which looks at its draws; none: no program of the game's has a part in it.
    pub temporal: Option<Box<super::temporal::Temporal>>,
}
const _: () = assert!(size_of::<Shared>() == 32);
/// `fgo_vk_watch_hooks`: what is C++ still.
#[repr(C)]
pub struct Hooks {
    /// The tiles the driver would draw this pass in; false: it does not tell.
    tiles: unsafe extern "C" fn(e: *mut c_void, info: *const vk::RenderingInfo, size: &mut [u32; 2]) -> bool,
    /// The user wants a picture of this frame.
    wanted: unsafe extern "C" fn() -> bool,
    facts: unsafe extern "C" fn(e: *mut c_void, out: *mut Facts),
}
/// `fgo_vk_facts`: the numbers of the run, and how long the driver took.
#[repr(C)]
pub struct Facts {
    device: *const c_char,
    driver: *const c_char,
    layers: *const c_char,
    overlays: *const c_char,
    /// In ticks and calls: recording, descriptors, submitting, presenting, the executor.
    ticks: *const [u64; 5],
    calls: *const [u64; 5],
    /// Since when they are counted, and for how many seconds.
    since: u64,
    seconds: f64,
    wait_ms: f64,
    compile_ms: f64,
    pipeline_ms: f64,
    numbers: [u64; NUMBERS.len()],
    vendor: u32,
    device_id: u32,
    api: u32,
    present_mode: i32,
    validation: u32,
    zero: u32,
}
const NUMBERS: [&str; 30] = [
    "swapchainRecreations",
    "calls",
    "unavailable",
    "errors",
    "draws",
    "presents",
    "stagesCompiled",
    "stagesFailed",
    "programsLinked",
    "programsFailed",
    "pipelines",
    "descriptorSets",
    "uniformUploads",
    "uniformBytes",
    "misalignedUniformCopies",
    "negativeOneDepthDraws",
    "maskedClears",
    "submissions",
    "barriers",
    "cpuWaits",
    "memoryBytes",
    "memoryHighWater",
    "memoryBlocks",
    "textureUploads",
    "textureUploadBytes",
    "handles",
    "validationErrors",
    "validationWarnings",
    "spirvCacheHits",
    "spirvCacheMisses",
];
const PRESENTS: usize = 5;

/* what of the next draws and passes is looked at (`WATCH_*`) */
/// What a draw reads, in words.
pub const TEXT: u32 = 1;
pub const DRAWS: u32 = 2;
pub const COUNTS: u32 = 4;
pub const TIMES: u32 = 8;
const MODES: u32 = 16;
pub const PASSES: u32 = 32;
pub const TEXTURES: u32 = 64;
/// The pass's mode (`FGO_VK_DIAG`) is above these.
pub const MODE: u32 = 8;

/* ---- the table of the passes: FGO_VK_PASS_CENSUS=N, every N-th frame */
const MOST_PASSES: usize = 255;
const MOST_SAMPLES: u64 = 400;
/// The GPU's own counts for a pass: vertices and primitives read, and what each stage had to do.
const COUNTED: usize = 5;
/// What one program drew in a pass.
#[derive(Clone, Copy, Default)]
struct Share {
    program: u32,
    vertices: u64,
    draws: u32,
    indexed: u32,
    instanced: u32,
    /// Draws of a geometry the program drew in this pass before.
    repeats: u32,
    /// Those of them with the same uniforms of the vertex stage, too.
    twins: u32,
}
#[derive(Default)]
struct Pass {
    size: [u32; 2],
    layers: u32,
    colors: u32,
    color: i32,
    depth: i32,
    draws: u32,
    /// Since the pass before.
    invalidations: u32,
    copies: u32,
    /// Something was drawn or cleared.
    begun: bool,
    /// The pass began by clearing all of it, which it loaded for nothing.
    clears_color: bool,
    clears_depth: bool,
    /// The first of its two timestamps.
    slot: u32,
    ended: bool,
    ended_by: String,
    detail: u32,
    /// Its attachments, in a number.
    target: u32,
    vertices: u64,
    tile: [u32; 2],
    shares: [Share; 6],
    counted: bool,
}
impl Pass {
    /// The program's, or room for it: the first ones have a place.
    fn share(&mut self, program: u32) -> Option<&mut Share> {
        self.shares.iter_mut().find(|s| s.vertices == 0 || s.program == program)
    }
}
#[derive(Default)]
struct Census {
    every: u64,
    samples: u64,
    times: vk::QueryPool,
    file: Option<File>,
    /// This frame is one.
    active: bool,
    /// The GPU is not done with it.
    pending: bool,
    present: u64,
    serial: u64,
    invalidations: u32,
    copies: u32,
    counts: vk::QueryPool,
    counts_wanted: bool,
    /// Of the open pass's draws.
    geometry: HashSet<u64>,
    exact: HashSet<u64>,
    /// Of the pass that begins; none: it is one too many.
    slot: Option<u32>,
    tile: [u32; 2],
    passes: Vec<Pass>,
}
impl Census {
    fn open(&mut self) -> Option<&mut Pass> {
        self.passes.last_mut().filter(|p| self.active && !p.ended)
    }
}

/* ---- the dump of a frame: FGO_VK_DUMP_FRAME=<presents> */
struct Item {
    pass: u32,
    slot: usize,
    texture: u32,
    draws: u32,
    format: F,
    size: [u32; 2],
    buffer: Buffer,
    texel: usize,
    programs: String,
    depth: bool,
}
#[derive(Default)]
struct Dump {
    /// The frames after this one.
    frames: Vec<u64>,
    pass: u32,
    draws: u32,
    programs: String,
    items: Vec<Item>,
    log: Vec<String>,
    /// The open pass's attachments; true: its depth.
    attached: Vec<(Attached, bool)>,
}
struct Content {
    present: u64,
    at: Instant,
    hash: u64,
    took: f64,
    size: [u32; 2],
}
type Ticks = [[u64; 5]; 2];
#[derive(Default)]
struct Watch {
    /// Anything is asked for: else the draws need not know more.
    any: bool,
    /// `FGO_VK_DIAG`: passes drawn wrong, to find what costs time on a GPU without counters.
    modes: Vec<(u32, u32)>,
    /// `FGO_VK_CALL_TIMING_FROM`, `_TO`.
    timing: bool,
    window: [u64; 2],
    at_window: Cell<[Ticks; 2]>,
    calls: RefCell<HashMap<CString, u64>>,
    /// A picture every 300 presents.
    periodic: bool,
    /// `FGO_GL_CAPTURE_EVERY`, `_FROM`, `_TO`.
    capture: [u64; 3],
    /// `FGO_VK_CONTENT_FRAMES`, and from which on.
    content: [u64; 2],
    contents: RefCell<Vec<Content>>,
    /// `FGO_VK_RENDER_CENSUS`: every N-th frame's draws by what they draw to.
    every: u64,
    targets: RefCell<BTreeMap<String, u64>>,
    target_file: RefCell<Option<File>>,
    texture_file: RefCell<Option<File>>,
    census: RefCell<Census>,
    /// The frame that is dumped next, 0 for none.
    frame: Cell<u64>,
    dump: RefCell<Dump>,
}

/// The number a variable begins with; 0 without one.
fn number(name: &str) -> i64 {
    env::var(name).map_or(0, |v| leading(&v))
}
fn leading(text: &str) -> i64 {
    let text = text.trim_start();
    let (sign, digits) = text.strip_prefix('-').map_or((1, text), |rest| (-1, rest));
    digits.bytes().take_while(u8::is_ascii_digit).fold(0i64, |n, d| n.saturating_mul(10).saturating_add(i64::from(d - b'0'))) * sign
}
/// Every so many; 0: never.
fn every(name: &str, least: i64) -> u64 {
    Some(number(name)).filter(|n| (least..=100_000).contains(n)).map_or(0, i64::unsigned_abs)
}
fn on(name: &str) -> bool {
    env::var(name).is_ok_and(|v| v == "1")
}
/// What cannot be written is not: nothing here matters to the game.
fn append(file: &mut Option<File>, path: &str, head: &str, text: &str) {
    if file.is_none() {
        *file = File::create(path).ok();
        if let Some(f) = file {
            _ = f.write_all(head.as_bytes());
        }
    }
    if let Some(f) = file {
        _ = f.write_all(text.as_bytes());
    }
}
/// # Safety
/// A C string that lives, or null.
unsafe fn told<'a>(s: *const c_char) -> std::borrow::Cow<'a, str> {
    if s.is_null() {
        return "".into();
    }
    // SAFETY: the caller's.
    unsafe { CStr::from_ptr(s) }.to_string_lossy()
}

impl Watch {
    fn new(timing: bool, log: impl Fn(u32, &str)) -> Self {
        let from_to = |from, to| [number(from), number(to)].map(|n| n.max(0) as u64);
        let mut w = Self {
            timing,
            periodic: !on("FGO_PORTABLE_PLAY") && env::var("FGO_CAPTURE_PERIODIC").as_deref() != Ok("0"),
            every: every("FGO_VK_RENDER_CENSUS", 1),
            ..Self::default()
        };
        for item in env::var("FGO_VK_DIAG").unwrap_or_default().split(',') {
            let Some((mode, pass)) = item.split_once(':') else { continue };
            let mode = ["scissor", "nofrag", "discard"].iter().position(|m| *m == mode);
            if let (Some(mode), Ok(pass)) = (mode, u32::try_from(leading(pass)))
                && w.modes.len() < 4
            {
                w.modes.push((pass, mode as u32 + 1));
            }
        }
        if !w.modes.is_empty() {
            log(0, "Vulkan diagnostic FGO_VK_DIAG active: the picture is deliberately wrong in the chosen passes");
        }
        let census = w.census.get_mut();
        census.every = every("FGO_VK_PASS_CENSUS", 2);
        census.counts_wanted = census.every != 0 && env::var("FGO_VK_PASS_STATS").is_ok_and(|v| v.starts_with('1'));
        if census.every != 0 {
            let text = "Vulkan pass census: every N-th frame timed per render pass (diagnostic; the sampled frames are serialised by their timestamps)";
            log(1, text);
        }
        let [from, to] = from_to("FGO_GL_CAPTURE_FROM", "FGO_GL_CAPTURE_TO");
        w.capture = [every("FGO_GL_CAPTURE_EVERY", 1), from, to];
        let frames = number("FGO_VK_CONTENT_FRAMES");
        if (1..=600).contains(&frames) {
            let from = if env::var_os("FGO_VK_CONTENT_FROM").is_some() { number("FGO_VK_CONTENT_FROM").max(1) } else { 1 };
            w.content = [frames as u64, from as u64];
            let text =
                "Vulkan framebuffer content measurement enabled: bounded synchronous readbacks, not a performance benchmark; raw changes include TAA jitter";
            log(1, text);
        }
        let mut frames = picture::presents(&env::var("FGO_VK_DUMP_FRAME").unwrap_or_default());
        frames.retain(|n| *n != 0);
        if !frames.is_empty() {
            w.frame.set(frames.remove(0));
        }
        w.dump.get_mut().frames = frames;
        if env::var_os("FGO_VK_CALL_TIMING_FROM").is_some() && env::var_os("FGO_VK_CALL_TIMING_TO").is_some() {
            w.window = from_to("FGO_VK_CALL_TIMING_FROM", "FGO_VK_CALL_TIMING_TO");
        }
        w.any = w.frame.get() != 0 || w.census.get_mut().every != 0 || w.every != 0 || timing || !w.modes.is_empty();
        w
    }
}
/// # Safety
/// The view of an executor that is being opened, on its thread, without a watch.
pub unsafe fn open(v: &images::View, timing: bool) {
    // SAFETY: the caller's.
    let (x, shared) = unsafe { (Executor::new(v), &mut *v.watching) };
    shared.watch = Some(Box::new(Watch::new(timing, |severity, text| x.gpu.log(severity, text))));
}
/// # Safety
/// The view of an executor, on its thread; the GPU is idle.
pub unsafe fn close(v: &images::View) {
    // SAFETY: the caller's.
    let (x, watch) = unsafe { (Executor::new(v), (*v.watching).watch.take()) };
    if let Some(mut watch) = watch {
        let census = watch.census.get_mut();
        x.gpu.destroy_query_pool(census.times);
        x.gpu.destroy_query_pool(census.counts);
    }
}

/// A shader's half of a float: 5 bits of exponent, and this many after it.
fn small_float(bits: u32, fraction: u32) -> f32 {
    let (exponent, rest) = (bits >> fraction & 31, bits & ((1 << fraction) - 1));
    let scale = |n: i32| f32::from_bits(((n + 127) as u32) << 23);
    match exponent {
        0 => rest as f32 * scale(-14 - fraction as i32),
        31 if rest != 0 => f32::NAN,
        31 => f32::INFINITY,
        _ => (rest | 1 << fraction) as f32 * scale(exponent as i32 - 15 - fraction as i32),
    }
}
fn half(bits: u16) -> f32 {
    let v = small_float(u32::from(bits) & 0x7FFF, 10);
    if bits >> 15 != 0 { -v } else { v }
}
/// Bytes of a pixel in a buffer.
fn texel(format: F, depth: bool) -> usize {
    match format {
        _ if depth => 4,
        F::R16G16B16A16_SFLOAT | F::D32_SFLOAT_S8_UINT => 8,
        F::R32G32B32A32_SFLOAT => 16,
        F::R8G8_UNORM | F::R16_SFLOAT => 2,
        F::R8_UNORM => 1,
        _ => 4,
    }
}
/// A pixel as four numbers.
fn pixel(format: F, depth: bool, b: &[u8]) -> [f32; 4] {
    let short = |n: usize| u16::from_le_bytes([b[n * 2], b[n * 2 + 1]]);
    let word = |n: usize| u32::from_le_bytes([b[n * 4], b[n * 4 + 1], b[n * 4 + 2], b[n * 4 + 3]]);
    let float = |n| f32::from_bits(word(n));
    let byte = |n: usize| f32::from(b[n]) / 255.0;
    let bits = |from: u32, count: u32| ((word(0) >> from & ((1 << count) - 1)) as f32) / ((1 << count) - 1) as f32;
    let gray = |v| [v, v, v, 1.0];
    match format {
        _ if depth => gray(float(0)),
        F::R8G8B8A8_UNORM | F::R8G8B8A8_SRGB => [byte(0), byte(1), byte(2), byte(3)],
        F::R16G16B16A16_SFLOAT => [0, 1, 2, 3].map(|n| half(short(n))),
        F::R32G32B32A32_SFLOAT => [0, 1, 2, 3].map(float),
        F::R16G16_SFLOAT => [half(short(0)), half(short(1)), 0.0, 1.0],
        F::R16G16_UNORM => [f32::from(short(0)) / 65535.0, f32::from(short(1)) / 65535.0, 0.0, 1.0],
        F::R16_SFLOAT => gray(half(short(0))),
        F::R32_SFLOAT => gray(float(0)),
        F::R8_UNORM => gray(byte(0)),
        F::R8G8_UNORM => [byte(0), byte(1), 0.0, 1.0],
        F::B10G11R11_UFLOAT_PACK32 => [small_float(word(0) & 2047, 6), small_float(word(0) >> 11 & 2047, 6), small_float(word(0) >> 22, 5), 1.0],
        F::A2B10G10R10_UNORM_PACK32 => [bits(0, 10), bits(10, 10), bits(20, 10), bits(30, 2)],
        _ => [byte(0), byte(1), byte(2), 1.0],
    }
}
const CACHED: Property = Property::from_raw(Property::HOST_VISIBLE.as_raw() | Property::HOST_COHERENT.as_raw());
/// Room for a copy of an image, in memory the CPU reads fast: what is made for writing is read a few MB in a second.
fn readback(gpu: &Gpu, bytes: u64) -> Option<Buffer> {
    gpu.buffer(bytes, vk::BufferUsageFlags::TRANSFER_DST, CACHED, CACHED | Property::HOST_CACHED, false).ok()
}

impl Calls<'_> {
    /// One change, or a copy: `f` calls nothing that comes back here.
    pub(super) fn watched<T>(&self, f: impl FnOnce(&Shared) -> T) -> T {
        // SAFETY: `new`'s, on one thread.
        f(unsafe { &*self.x.v.watching })
    }
    /// None before `open` and after `close`.
    fn own(&self) -> Option<&Watch> {
        // SAFETY: as above; the watch is in a box of its own, which stays until the executor closes.
        unsafe { (*self.x.v.watching).watch.as_deref() }
    }
    fn watch_hooks(&self) -> (&Hooks, *mut c_void) {
        // SAFETY: the bridge's, for good.
        (unsafe { &*self.x.v.hooks }, self.x.v.executor)
    }
    /// The run's folder, if it has one.
    pub(super) fn folder(&self) -> Option<String> {
        // SAFETY: the executor's string.
        let folder = self.watched(|s| unsafe { told(s.directory) }.into_owned());
        Some(folder).filter(|f| !f.is_empty())
    }
    pub(super) fn count_present(&self) {
        // SAFETY: as above, for this change only.
        unsafe { (*self.x.v.watching).presents += 1 }
    }
    pub(super) fn presents(&self) -> u64 {
        self.watched(|s| s.presents)
    }
    fn dumping(&self, w: &Watch) -> bool {
        let frame = w.frame.get();
        frame != 0 && self.presents() + 1 == frame
    }
    /// What of the next draws and passes is looked at.
    pub fn watch(&self) -> u32 {
        let (temporal, presents) = self.watched(|s| (s.temporal.is_some(), s.presents));
        let mut all = if temporal { DRAWS } else { 0 };
        let Some(w) = self.own().filter(|w| w.any) else { return all };
        if self.dumping(w) {
            all |= TEXT | DRAWS | PASSES;
        }
        if w.census.borrow().active {
            all |= PASSES | COUNTS;
        }
        if w.every != 0 {
            all |= TEXTURES | COUNTS;
        }
        if w.timing && (w.window[0]..w.window[1]).contains(&presents) {
            all |= TIMES;
        }
        if !w.modes.is_empty() {
            let pass = self.pass_number();
            let mode = w.modes.iter().find(|m| m.0 == pass).map_or(0, |m| m.1);
            all |= MODES | mode << MODE;
        }
        all
    }

    /* ---- draws */
    /// A draw is ready, with `DRAWS`.
    pub fn drawn_with(&self, program: *mut ProgramState) {
        if let Some(w) = self.own().filter(|w| self.dumping(w)) {
            let mut dump = w.dump.borrow_mut();
            dump.draws += 1;
            // SAFETY: a program that lives, or none.
            let name = format!(" {} ", unsafe { program.as_ref() }.map_or(0, |p| p.name));
            if !dump.programs.contains(&name) && dump.programs.len() < 400 {
                dump.programs.push_str(&name);
            }
        }
        if let Some(stage) = self.stage().filter(|_| !program.is_null()) {
            // SAFETY: a program that lives.
            unsafe { self.stage_noted(stage, program) }
        }
    }
    /// A line of the dump.
    pub fn text(&self, what: &str) {
        if let Some(w) = self.own().filter(|w| self.dumping(w)) {
            w.dump.borrow_mut().log.push(what.to_owned());
        }
    }
    /// One draw of the GPU's, with `COUNTS`.
    pub(super) fn drew(&self, what: &Drawn) {
        let Some(w) = self.own() else { return };
        // SAFETY: a program that lives, or none.
        let program = unsafe { self.c.current().as_ref() };
        let name = program.map_or(0, |p| p.name);
        let mut census = w.census.borrow_mut();
        let Some(pass) = census.open() else { return };
        pass.vertices += what.vertices;
        let Some(share) = pass.share(name) else { return };
        share.program = name;
        share.vertices += what.vertices;
        if !what.geometry {
            return;
        }
        share.draws += 1;
        share.indexed += u32::from(what.indexed);
        share.instanced += u32::from(what.instances > 1);
        let words =
            [name.into(), what.indexed.into(), what.instances.into(), what.index_buffer, what.first, what.count, what.base_vertex as u64, what.vertex_hash];
        let mut hash = words.iter().fold(0xcbf2_9ce4_8422_2325u64, |h, word| {
            let h = (h ^ word).wrapping_mul(0x100_0000_01b3);
            h ^ h >> 29
        });
        if census.geometry.insert(hash) {
            return;
        }
        if let Some(p) = program.filter(|p| !p.loose[programs::VERTEX].is_null()) {
            // SAFETY: the stage's block.
            let block = unsafe { slice::from_raw_parts(p.loose[programs::VERTEX], p.loose_bytes[programs::VERTEX] as usize) };
            hash = block.iter().fold(hash, |h, b| (h ^ u64::from(*b)).wrapping_mul(0x100_0000_01b3));
        }
        let twin = !census.exact.insert(hash);
        if let Some(share) = census.open().and_then(|p| p.share(name)) {
            share.repeats += 1;
            share.twins += u32::from(twin);
        }
    }
    /// One draw of the game's, with `COUNTS`.
    pub(super) fn drawn(&self) {
        let Some(w) = self.own() else { return };
        if w.every != 0 && (self.presents() + 1).is_multiple_of(w.every) {
            let pass = self.drawing(|d| d.pass());
            let (viewport, framebuffer) = self.state(|s| (s.viewport, s.draw_framebuffer));
            let [width, height] = pass.size;
            let (color, depth) = (pass.colors[0].as_raw(), pass.depth.as_raw());
            let key = format!("{width}\t{height}\t{}\t{}\t{color}\t{depth}\t{}x{}\t{framebuffer}", pass.layers, pass.count, viewport[2], viewport[3]);
            *w.targets.borrow_mut().entry(key).or_default() += 1;
        }
        if let Some(pass) = w.census.borrow_mut().open() {
            pass.draws += 1;
            pass.begun = true;
        }
    }

    /* ---- passes, with `PASSES` */
    pub(super) fn pass_opening(&self, cmd: vk::CommandBuffer, what: &Begin) {
        let Some(w) = self.own() else { return };
        let census = &mut *w.census.borrow_mut();
        census.tile = [0; 2];
        census.slot = (census.active && census.passes.len() < MOST_PASSES).then_some(2 * census.passes.len() as u32);
        if let Some(slot) = census.slot {
            /* after every command before it */
            self.x.gpu.timestamp(cmd, Stage::ALL_COMMANDS, census.times, slot);
            let (hooks, e) = self.watch_hooks();
            let mut tile = [0; 2];
            // SAFETY: the executor, on its thread, and a pass that is about to begin.
            if unsafe { (hooks.tiles)(e, what.info, &mut tile) } {
                census.tile = tile;
            }
        }
    }
    pub(super) fn pass_opened(&self, cmd: vk::CommandBuffer, what: &Begin) {
        let Some(w) = self.own() else { return };
        {
            let census = &mut *w.census.borrow_mut();
            if let Some(slot) = census.slot {
                let open = self.drawing(|d| d.pass());
                // SAFETY: the pass's key, which lives for this call.
                let key = unsafe { slice::from_raw_parts(what.key, what.key_words as usize) };
                let target = key.iter().flat_map(|k| k.to_le_bytes()).fold(0x811C_9DC5u32, |h, b| (h ^ u32::from(b)).wrapping_mul(0x0100_0193));
                let counted = census.counts != vk::QueryPool::null();
                if counted {
                    let gpu = &self.x.gpu;
                    call!(gpu.CmdBeginQuery(cmd, census.counts, slot / 2, vk::QueryControlFlags::empty()));
                }
                census.geometry.clear();
                census.exact.clear();
                census.passes.push(Pass {
                    size: open.size,
                    layers: open.layers,
                    colors: open.count,
                    color: open.colors[0].as_raw(),
                    depth: open.depth.as_raw(),
                    invalidations: std::mem::take(&mut census.invalidations),
                    copies: std::mem::take(&mut census.copies),
                    slot,
                    target,
                    tile: census.tile,
                    counted,
                    ..Pass::default()
                });
            }
        }
        if self.dumping(w) {
            let dump = &mut *w.dump.borrow_mut();
            // SAFETY: the pass's list, which lives for this call.
            let colors = unsafe { slice::from_raw_parts(what.colors, what.count as usize) };
            let all = colors.iter().map(|a| (*a, false)).chain([(what.depth, true)]);
            dump.attached = all.filter(|(a, _)| !a.texture.is_null()).collect();
            dump.draws = 0;
            dump.programs.clear();
        }
    }
    pub(super) fn pass_ending(&self, cmd: vk::CommandBuffer) {
        let Some(w) = self.own() else { return };
        let mut census = w.census.borrow_mut();
        let counts = census.counts;
        if let Some(pass) = census.open().filter(|p| p.counted) {
            let gpu = &self.x.gpu;
            call!(gpu.CmdEndQuery(cmd, counts, pass.slot / 2));
        }
    }
    pub(super) fn pass_ended(&self, cmd: vk::CommandBuffer, reason: *const c_char, detail: u32) {
        let Some(w) = self.own() else { return };
        let mut census = w.census.borrow_mut();
        let times = census.times;
        if let Some(pass) = census.open() {
            self.x.gpu.timestamp(cmd, Stage::ALL_COMMANDS, times, pass.slot + 1);
            // SAFETY: a constant, or null.
            pass.ended_by = if reason.is_null() { "other".into() } else { unsafe { told(reason) }.into_owned() };
            (pass.ended, pass.detail) = (true, detail);
        }
    }
    /// What the pass wrote can be read: the dump copies its attachments.
    pub(super) fn pass_visible(&self, cmd: vk::CommandBuffer) {
        let Some(w) = self.own().filter(|w| self.dumping(w)) else { return };
        let dump = &mut *w.dump.borrow_mut();
        let attached = std::mem::take(&mut dump.attached);
        if attached.is_empty() {
            return;
        }
        let (gpu, pass) = (&self.x.gpu, dump.pass);
        dump.pass += 1;
        if dump.draws == 0 {
            return;
        }
        for (slot, (a, depth)) in attached.iter().enumerate() {
            // SAFETY: a texture of the executor's that lives: this pass drew to it.
            let Some(t) = unsafe { a.texture.as_ref() }.filter(|t| t.allocated) else { continue };
            let size = super::passes::level_size(t, a.level);
            let texel = texel(t.format, *depth);
            let Some(buffer) = readback(gpu, u64::from(size[0]) * u64::from(size[1]) * texel as u64) else { continue };
            let region = vk::BufferImageCopy {
                image_subresource: vk::ImageSubresourceLayers {
                    aspect_mask: if *depth { Aspect::DEPTH } else { Aspect::COLOR },
                    mip_level: t.first_level + a.level,
                    base_array_layer: t.first_layer + a.layer.max(0) as u32,
                    layer_count: 1,
                },
                image_extent: vk::Extent3D { width: size[0], height: size[1], depth: 1 },
                ..Default::default()
            };
            call!(gpu.CmdCopyImageToBuffer(cmd, super::passes::root(t).0, vk::ImageLayout::GENERAL, buffer.handle, 1, &region));
            let (programs, draws) = (dump.programs.clone(), dump.draws);
            dump.items.push(Item { pass, slot, texture: t.name, draws, format: t.format, size, buffer, texel, programs, depth: *depth });
        }
        let after = vk::MemoryBarrier2::default()
            .src_stage_mask(Stage::COPY)
            .src_access_mask(Access::TRANSFER_READ)
            .dst_stage_mask(Stage::ALL_COMMANDS)
            .dst_access_mask(Access::MEMORY_WRITE);
        gpu.pipeline_barrier(cmd, &[after], &[]);
        let line = format!("pass {pass}: {} draws, programs{}", dump.draws, dump.programs);
        dump.log.push(line);
    }
    /// A clear in the open pass: is it what the pass begins with, and of all of it?
    pub(super) fn pass_cleared(&self, colors: bool, depth: bool, area: vk::Rect2D) {
        let Some(w) = self.own() else { return };
        let [width, height] = self.drawing(|d| d.pass()).size;
        let whole = area.offset == vk::Offset2D::default() && area.extent == vk::Extent2D { width, height };
        if let Some(pass) = w.census.borrow_mut().open() {
            if !pass.begun && whole {
                (pass.clears_color, pass.clears_depth) = (colors, depth);
            }
            pass.begun = true;
        }
    }
    pub(super) fn copied_between(&self) {
        if let Some(w) = self.own() {
            w.census.borrow_mut().copies += 1;
        }
    }
    pub(super) fn invalidated(&self) {
        if let Some(w) = self.own() {
            w.census.borrow_mut().invalidations += 1;
        }
    }
    /// A texture gets storage, with `TEXTURES`.
    pub(super) fn texture_stored(&self, t: &Texture, levels: u32, internal: u32, [width, height, depth]: [u32; 3]) {
        let (Some(w), Some(folder)) = (self.own(), self.folder()) else { return };
        let line = format!("{}\t{}\t0x{:x}\t0x{internal:x}\t{width}\t{height}\t{depth}\t{levels}\n", self.presents(), t.name, t.target);
        let head = "present\tname\ttarget\tinternal\tw\th\tdepth\tlevels\n";
        append(&mut w.texture_file.borrow_mut(), &format!("{folder}/texture-census.tsv"), head, &line);
    }

    /* ---- commands */
    /// With `TEXT`: the ones that say what is drawn, and from where.
    pub fn command(&self, name: &str, a: &Args) {
        let of = ["glVertex", "glBindVertex", "glBufferAddressRange", "glEnableVertex", "glDisableVertex", "glDraw", "glMultiDraw", "glUseProgram"];
        if of.iter().any(|begin| name.starts_with(begin)) {
            let mut line = format!("call {name}");
            a.i[..6].iter().for_each(|i| _ = write!(line, " {i:x}"));
            self.text(&line);
        }
    }
    /// With `FGO_VK_CALL_TIMING`.
    pub fn timed(&self, name: &CStr) {
        let Some(w) = self.own().filter(|w| (w.window[0]..w.window[1]).contains(&self.presents())) else { return };
        let mut calls = w.calls.borrow_mut();
        match calls.get_mut(name) {
            Some(n) => *n += 1,
            None => _ = calls.insert(name.to_owned(), 1),
        }
    }

    /* ---- presents */
    /// The frame is whole.
    pub fn frame(&self, n: u64) {
        let (Some(w), (hooks, _)) = (self.own(), self.watch_hooks()) else { return };
        let [every, from, to] = w.capture;
        let asked = every != 0 && n >= from && (to == 0 || n <= to) && n.is_multiple_of(every);
        // SAFETY: two numbers of the runtime's.
        let save = matches!(n, 0..=4 | 8 | 16 | 32 | 64 | 120) || w.periodic && n.is_multiple_of(300) || asked || unsafe { (hooks.wanted)() };
        let [count, from] = w.content;
        let measure = count != 0 && n >= from && n - from < count;
        if save || measure {
            _ = self.capture(w, n, save, measure);
        }
    }
    fn capture(&self, w: &Watch, present: u64, save: bool, measure: bool) -> Option<()> {
        let folder = self.folder()?;
        let (began, gpu) = (Instant::now(), &self.x.gpu);
        let cmd = self.cmd();
        self.end_pass(None);
        let (color, size) = self.objects(|o| (o.color, [o.width, o.height]));
        let bytes = size[0] as usize * size[1] as usize * 4;
        let mut buffer = readback(gpu, bytes as u64)?;
        gpu.barrier(BEFORE[0], BEFORE[1]);
        let part = vk::ImageSubresourceLayers { aspect_mask: Aspect::COLOR, mip_level: 0, base_array_layer: 0, layer_count: 1 };
        let image_extent = vk::Extent3D { width: size[0], height: size[1], depth: 1 };
        let region = vk::BufferImageCopy { image_subresource: part, image_extent, ..Default::default() };
        // SAFETY: the default framebuffer's, for as long as the executor lives.
        let image = unsafe { (*color).image };
        call!(gpu.CmdCopyImageToBuffer(cmd, image, vk::ImageLayout::GENERAL, buffer.handle, 1, &region));
        gpu.barrier(AFTER[0], AFTER[1]);
        // SAFETY: the device's, on its thread.
        let submitted = || unsafe { *self.x.v.submitted };
        if gpu.submit().is_ok() && gpu.wait_for(submitted()).is_ok() {
            let pixels = buffer.bytes(bytes);
            if measure {
                let hash = pixels.iter().fold(0xcbf2_9ce4_8422_2325u64, |h, b| (h ^ u64::from(*b)).wrapping_mul(0x100_0000_01b3));
                let content = Content { present, at: Instant::now(), hash, took: began.elapsed().as_secs_f64(), size };
                w.contents.borrow_mut().push(content);
            }
            if save {
                /* the lowest row is the first */
                _ = picture::write(Path::new(&format!("{folder}/present_{present:06}.bmp")), size, pixels, false, true);
            }
        }
        gpu.free_buffer(&mut buffer);
        Some(())
    }
    /// The frame is on its way.
    pub fn frame_submitted(&self, n: u64) {
        let Some(w) = self.own() else { return };
        {
            let mut census = w.census.borrow_mut();
            if census.active {
                // SAFETY: the device's, on its thread.
                let serial = unsafe { *self.x.v.submitted };
                (census.active, census.pending, census.serial, census.present) = (false, true, serial, n);
            }
        }
        if self.dumping(w) {
            self.write_dump(w);
        }
        let targets = std::mem::take(&mut *w.targets.borrow_mut());
        if let Some(folder) = self.folder().filter(|_| !targets.is_empty()) {
            let present = self.presents() + 1;
            let text: String = targets.iter().map(|(key, draws)| format!("{present}\t{key}\t{draws}\n")).collect();
            let head = "present\ttarget_w\ttarget_h\tlayers\tcolors\tcolor0_format\tdepth_format\tviewport\tdraw_fb\tdraws\n";
            append(&mut w.target_file.borrow_mut(), &format!("{folder}/render-census.tsv"), head, &text);
        }
    }
    /// `presents` counts it.
    pub fn frame_presented(&self) {
        let Some(w) = self.own().filter(|w| w.timing) else { return };
        let presents = self.presents();
        for n in (0..2).filter(|n| w.window[*n] == presents) {
            let facts = self.facts();
            let mut all = w.at_window.get();
            // SAFETY: the renderer's numbers, on its thread.
            all[n] = unsafe { [*facts.ticks, *facts.calls] };
            w.at_window.set(all);
        }
    }
    fn facts(&self) -> Facts {
        let mut out = std::mem::MaybeUninit::<Facts>::zeroed();
        let (hooks, e) = self.watch_hooks();
        // SAFETY: the executor, on its thread; all of it is numbers and addresses, which may be 0.
        unsafe {
            (hooks.facts)(e, out.as_mut_ptr());
            out.assume_init()
        }
    }
    /// The GPU may be done with more frames: the table of the one that was looked at, and whether the next one is.
    pub fn frame_over(&self) {
        let Some(w) = self.own().filter(|w| w.any) else { return };
        let (gpu, mut census) = (&self.x.gpu, w.census.borrow_mut());
        if census.pending && census.serial <= gpu.completed() {
            census.pending = false;
            census.samples += 1;
            let passes = std::mem::take(&mut census.passes);
            let text: String = passes.iter().enumerate().map(|(n, p)| self.pass_row(&census, n, p)).collect();
            if let Some(folder) = self.folder() {
                append(&mut census.file, &format!("{folder}/pass-census.tsv"), PASS_HEAD, &text);
            }
        }
        let next = census.every != 0 && (self.presents() + 1).is_multiple_of(census.every);
        if !next || census.pending || census.active || census.samples >= MOST_SAMPLES {
            return;
        }
        let most = MOST_PASSES as u32;
        let info = vk::QueryPoolCreateInfo::default();
        if census.times == vk::QueryPool::null() {
            match gpu.query_pool(&info.query_type(vk::QueryType::TIMESTAMP).query_count(2 * most)) {
                Ok(pool) => census.times = pool,
                Err(_) => census.every = 0,
            }
        }
        if census.counts_wanted && census.counts == vk::QueryPool::null() && self.x.v.can & programs::PIPELINE_STATISTICS != 0 {
            use vk::QueryPipelineStatisticFlags as Counted;
            let what = Counted::INPUT_ASSEMBLY_VERTICES
                | Counted::INPUT_ASSEMBLY_PRIMITIVES
                | Counted::VERTEX_SHADER_INVOCATIONS
                | Counted::CLIPPING_PRIMITIVES
                | Counted::FRAGMENT_SHADER_INVOCATIONS;
            let made = gpu.query_pool(&info.query_type(vk::QueryType::PIPELINE_STATISTICS).query_count(most).pipeline_statistics(what));
            census.counts_wanted = made.is_ok();
            census.counts = made.unwrap_or_default();
            let text = if census.counts_wanted { "pipeline statistics per pass" } else { "pipeline statistics query pool not created" };
            gpu.log(1, &format!("Vulkan pass census: {text}"));
        }
        if census.times != vk::QueryPool::null() {
            gpu.reset_queries(census.times, 0, 2 * most);
            if census.counts != vk::QueryPool::null() {
                gpu.reset_queries(census.counts, 0, most);
            }
            census.active = true;
            (census.invalidations, census.copies) = (0, 0);
        }
    }
    fn pass_row(&self, census: &Census, n: usize, p: &Pass) -> String {
        let gpu = &self.x.gpu;
        let mut counts = String::from("-\t-\t-\t-\t-");
        if p.counted && p.ended {
            let mut all = [0u64; COUNTED];
            let bytes = size_of_val(&all);
            let to = all.as_mut_ptr().cast();
            if call!(gpu.GetQueryPoolResults(gpu.device, census.counts, p.slot / 2, 1, bytes, to, bytes as u64, vk::QueryResultFlags::TYPE_64))
                == vk::Result::SUCCESS
            {
                counts = all.map(|n| n.to_string()).join("\t");
            }
        }
        let times = if p.ended { gpu.timestamps(census.times, p.slot).ok() } else { None };
        let us = times.filter(|[from, to]| to >= from).map_or(-1.0, |[from, to]| (to - from) as f64 * f64::from(gpu.timestamp_period) / 1e3);
        let shares: Vec<_> = p.shares.iter().take_while(|s| s.vertices != 0).collect();
        let shares: Vec<_> =
            shares.iter().map(|s| format!("{}:{}:{}:{}:{}:{}:{}", s.program, s.vertices, s.draws, s.indexed, s.instanced, s.repeats, s.twins)).collect();
        let shares = if shares.is_empty() { "-".into() } else { shares.join(",") };
        let ended = if p.ended { &p.ended_by } else { "open" };
        let ([width, height], [tile_width, tile_height]) = (p.size, p.tile);
        let mut row = format!("{}\t{n}\t{width}\t{height}\t{}\t{}\t{}\t{}\t{}", census.present, p.layers, p.colors, p.color, p.depth, p.draws);
        _ = write!(row, "\t{}\t{}\t{}\t{}", u8::from(p.clears_color), u8::from(p.clears_depth), p.invalidations, p.copies);
        _ = writeln!(row, "\t{us:.1}\t{ended}\t{:08x}\t{:x}\t{}\t{tile_width}\t{tile_height}\t{shares}\t{counts}", p.target, p.detail, p.vertices);
        row
    }

    /* ---- the dump's files */
    fn write_dump(&self, w: &Watch) {
        let dump = &mut *w.dump.borrow_mut();
        if dump.items.is_empty() && dump.log.is_empty() {
            return;
        }
        let (gpu, frame) = (&self.x.gpu, w.frame.get());
        gpu.drain();
        let folder = format!("{}/vkdump_{frame}", self.folder().unwrap_or_default());
        _ = fs::create_dir(&folder);
        let raw = env::var("FGO_VK_DUMP_RAW").is_ok_and(|v| v.starts_with('1'));
        let mut index = format!("# frame {frame}\n");
        dump.log.iter().for_each(|line| _ = writeln!(index, "# {line}"));
        index.push_str("file\tpass\tslot\ttexture\tformat\tw\th\tdraws\tmin_r\tmax_r\tmin_g\tmax_g\tmin_b\tmax_b\tmin_a\tmax_a\tnan\tinf\tprograms\n");
        let count = dump.items.len();
        for mut item in dump.items.drain(..) {
            index.push_str(&item.write(&folder, raw));
            gpu.free_buffer(&mut item.buffer);
        }
        _ = fs::write(format!("{folder}/index.tsv"), index);
        _ = fs::write(format!("{folder}/handles.tsv"), self.handle_table());
        _ = fs::write(format!("{folder}/programs.tsv"), self.program_table());
        gpu.log(0, &format!("vulkan executor: frame {frame} dumped to {folder} ({count} attachments)"));
        dump.log.clear();
        dump.pass = 0;
        w.frame.set(if dump.frames.is_empty() { 0 } else { dump.frames.remove(0) });
    }
    /// The shaders' texture handles, with what each of them samples.
    fn handle_table(&self) -> String {
        let mut out = String::from("slot\ttexture\tsampler\tresident\tformat\tw\th\tlayers\ttarget\tcompare\tmin\tmag\twrap\n");
        let objects = self.c.objects();
        for slot in 1..objects.handles() as u64 {
            let Some(h) = objects.handle(slot).filter(|h| h.live) else { continue };
            // SAFETY: the executor's, copied, or null.
            let (texture, sampler) = unsafe { (objects.address(h.texture).as_ref().copied(), objects.sampler(h.sampler).as_ref().copied()) };
            let sampler = sampler.filter(|_| h.sampler != 0).or(texture.map(|t| t.sampler));
            let of = texture.map_or([0; 4], |t| [t.width, t.height, t.layers, t.target]);
            let [compare, min, mag, wrap] = sampler.map_or([0; 4], |s| [s.compare_mode, s.min_filter, s.mag_filter, s.wrap[0]]);
            let format = texture.map_or(-1, |t| t.format.as_raw());
            _ = write!(out, "{slot:x}\t{}\t{}\t{}\t{format}\t{}\t{}\t{}\t{:x}", h.texture, h.sampler, u8::from(h.resident), of[0], of[1], of[2], of[3]);
            _ = writeln!(out, "\t{compare:x}\t{min:x}\t{mag:x}\t{wrap:x}");
        }
        out
    }
    /// The shaders each program is made of, by the names their sources have in the run's folder.
    fn program_table(&self) -> String {
        let programs = self.c.programs();
        let mut all = vec![ptr::null_mut(); programs.list(&mut [])];
        programs.list(&mut all);
        let mut out = String::from("program\tlinked\tstages\n");
        for p in all {
            // SAFETY: a program and its shaders, which live.
            let p = unsafe { &*p };
            _ = write!(out, "{}\t{}\t", p.name, u8::from(p.linked));
            for s in p.attached.list() {
                // SAFETY: as above.
                let s = unsafe { &**s };
                let hash = s.source.list().iter().fold(0xcbf2_9ce4_8422_2325u64, |h, b| (h ^ u64::from(*b)).wrapping_mul(0x100_0000_01b3));
                _ = write!(out, "{:04x}_{hash:016x} ", s.kind);
            }
            out.push('\n');
        }
        out
    }

    /* ---- the report */
    pub fn report(&self) {
        let (Some(w), Some(folder)) = (self.own(), self.folder()) else { return };
        let calls = w.calls.borrow();
        if !calls.is_empty() {
            let mut all: Vec<_> = calls.iter().collect();
            all.sort_unstable_by(|a, b| b.1.cmp(a.1).then_with(|| a.0.cmp(b.0)));
            let frames = w.window[1].wrapping_sub(w.window[0]) as f64;
            let rows: String = all.iter().map(|(name, n)| format!("{}\t{:.2}\n", name.to_string_lossy(), **n as f64 / frames)).collect();
            _ = fs::write(format!("{folder}/vulkan-calls.tsv"), format!("call\tper_frame\n{rows}"));
        }
        let contents = w.contents.borrow();
        if let Some(first) = contents.first() {
            let mut out = String::from("present\twall_ms\trgba_fnv1a64\treadback_and_hash_ms\twidth\theight\n");
            for c in contents.iter() {
                let wall = c.at.duration_since(first.at).as_secs_f64() * 1e3;
                _ = writeln!(out, "{}\t{wall:.3}\t{:016x}\t{:.3}\t{}\t{}", c.present, c.hash, c.took * 1e3, c.size[0], c.size[1]);
            }
            if fs::write(format!("{folder}/frame-content.tsv"), out).is_err() {
                self.x.note(c"content-report", "could not write bounded frame-content.tsv");
            }
        }
        _ = fs::write(format!("{folder}/vulkan-runtime.json"), self.summary(w, &self.facts()));
    }
    fn summary(&self, w: &Watch, f: &Facts) -> String {
        // SAFETY: strings of the executor's, for this call.
        let [device, driver, layers, overlays] = unsafe { [f.device, f.driver, f.layers, f.overlays].map(|s| told(s)) };
        let api = [vk::api_version_major(f.api), vk::api_version_minor(f.api), vk::api_version_patch(f.api)].map(|n| n.to_string()).join(".");
        let numbers = |which: std::ops::Range<usize>| which.map(|n| format!("\"{}\":{},", NUMBERS[n], f.numbers[n])).collect::<String>();
        let mut out = format!("{{\"schema\":\"fgoac.vulkan-runtime/1\",\"device\":\"{device}\",\"driver\":\"{driver}\",");
        _ = write!(out, "\"vendor\":{},\"deviceId\":{},\"api\":\"{api}\",\"presentMode\":{},", f.vendor, f.device_id, f.present_mode);
        _ = write!(out, "{}\"layersLoaded\":\"{layers}\",\"overlayHooks\":\"{overlays}\",{}", numbers(0..1), numbers(1..20));
        _ = write!(out, "\"cpuWaitMs\":{:.1},{}", f.wait_ms, numbers(20..26));
        _ = write!(out, "\"compileMs\":{:.1},\"pipelineMs\":{:.1},\"validation\":{},{}", f.compile_ms, f.pipeline_ms, f.validation != 0, numbers(26..28));
        let mut gpu = self.x.frame_times();
        gpu.sort_unstable_by(f32::total_cmp);
        let at = |q: f64| gpu.get(((q * gpu.len() as f64) as usize).min(gpu.len().saturating_sub(1))).copied().unwrap_or(0.0);
        _ = write!(out, "\"gpuFrames\":{},\"gpuFrameMsMedian\":{:.2},\"gpuFrameMsP95\":{:.2},\"gpuFrameMsP99\":{:.2},", gpu.len(), at(0.5), at(0.95), at(0.99));
        _ = write!(out, "{}\"notes\":{{", numbers(28..30));
        if w.timing {
            self.timings(&mut out, w, f);
        }
        _ = writeln!(out, "{}}}}}", self.x.notes());
        out
    }
    /// How long the driver, and the executor with it, took in a frame.
    fn timings(&self, out: &mut String, w: &Watch, f: &Facts) {
        let rate = ticks().wrapping_sub(f.since) as f64 / f.seconds;
        let ms = |ticks: u64, frames: f64| ticks as f64 / rate * 1e3 / frames;
        // SAFETY: the renderer's numbers, on its thread.
        let ([spent, calls], stages) = unsafe { ([*f.ticks, *f.calls], *self.x.v.stage_ticks) };
        let names = ["record", "descriptors", "submit", "present", "executor"];
        let list = |names: &[&str], value: &dyn Fn(usize) -> String| {
            names.iter().enumerate().map(|(n, name)| format!("\"{name}\":{}", value(n))).collect::<Vec<_>>().join(",")
        };
        let presents = f.numbers[PRESENTS].max(1) as f64;
        _ = write!(out, "\"driverCallMsPerFrame\":{{{}}},", list(&names[..4], &|n| format!("{:.3}", ms(spent[n], presents))));
        _ = write!(out, "\"driverCallsPerFrame\":{{{}}},", list(&names[..4], &|n| format!("{:.1}", calls[n] as f64 / presents)));
        _ = write!(out, "\"executorMsPerFrame\":{:.3},", ms(spent[4], presents));
        let ([first, last], [from, to]) = (w.at_window.get(), w.window);
        if to <= from || last[0][4] == 0 {
            return;
        }
        let frames = (to - from) as f64;
        _ = write!(out, "\"callWindow\":{{\"fromPresent\":{from},\"toPresent\":{to},");
        _ = write!(out, "\"msPerFrame\":{{{}}},", list(&names, &|n| format!("{:.3}", ms(last[0][n].wrapping_sub(first[0][n]), frames))));
        _ = write!(out, "\"callsPerFrame\":{{{}}}}},", list(&names, &|n| format!("{:.1}", last[1][n].wrapping_sub(first[1][n]) as f64 / frames)));
        let names = ["setup_and_key", "pipeline_lookup", "dynamic_state", "descriptors", "vertex_buffers", "index_buffer"];
        _ = write!(out, "\"drawStagesMsPerFrame\":{{{}}},", list(&names, &|n| format!("{:.3}", ms(stages[n], frames))));
    }
}
const PASS_HEAD: &str = "present\tpass\ttarget_w\ttarget_h\tlayers\tcolors\tcolor0_format\tdepth_format\tdraws\tclear_color_at_start\tclear_depth_at_start\tinvalidations_before\tcopies_before\tgpu_us\tended_by\ttarget_id\tend_detail\tvertices\ttile_w\ttile_h\tprograms\tia_vertices\tia_primitives\tvs_invocations\tclip_primitives\tfs_invocations\n";
impl Item {
    /// Its picture, and its line in the index.
    fn write(&self, folder: &str, raw: bool) -> String {
        let [width, height] = self.size;
        let count = width as usize * height as usize;
        let pixels: Vec<_> = self.buffer.bytes(count * self.texel).chunks_exact(self.texel).map(|b| pixel(self.format, self.depth, b)).collect();
        let (mut least, mut most) = ([f32::INFINITY; 4], [f32::NEG_INFINITY; 4]);
        let (mut nans, mut infinities) = (0u64, 0u64);
        for (n, v) in pixels.iter().flat_map(|p| p.iter().enumerate()) {
            if v.is_nan() {
                nans += 1;
            } else if v.is_infinite() {
                infinities += 1;
            } else {
                (least[n], most[n]) = (least[n].min(*v), most[n].max(*v));
            }
        }
        let name = format!("{:03}_{}_t{}{}.bmp", self.pass, self.slot, self.texture, if self.depth { "_depth" } else { "" });
        if raw {
            let values: Vec<_> = pixels.iter().flatten().flat_map(|v| v.to_le_bytes()).collect();
            _ = fs::write(format!("{folder}/{name}.f32"), values);
        }
        /* a depth is shown from its least to its most */
        let (low, mut high) = if self.depth { (least[0], most[0]) } else { (0.0, 1.0) };
        if high <= low {
            high = low + 1e-6;
        }
        let shade = |v: f32| {
            let v = (v - low) / (high - low);
            ((if v.is_nan() { 1.0 } else { v.clamp(0.0, 1.0) }) * 255.0 + 0.5) as u8
        };
        let shown: Vec<_> = pixels.iter().flat_map(|p| [shade(p[0]), shade(p[1]), shade(p[2]), 255]).collect();
        _ = picture::write(Path::new(&format!("{folder}/{name}")), self.size, &shown, false, true);
        let mut line = format!("{name}\t{}\t{}\t{}\t{}\t{width}\t{height}\t{}", self.pass, self.slot, self.texture, self.format.as_raw(), self.draws);
        least.iter().zip(&most).for_each(|(a, b)| _ = write!(line, "\t{}\t{}", G((*a).into()), G((*b).into())));
        _ = writeln!(line, "\t{nans}\t{infinities}\t{}", self.programs);
        line
    }
}
