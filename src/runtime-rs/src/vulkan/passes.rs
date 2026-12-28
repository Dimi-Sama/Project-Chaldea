//! The passes the game draws in, and what goes between them (`vk_gl_pass.cpp` is the C++ version): the open command
//! buffer, framebuffers, clears, copies between images, barriers, queries and syncs.
//!
//! A pass begins with the first draw or clear and goes on for as long as the attachments are the same and nothing else has
//! to be recorded. What watches the passes is in `watch`.
use super::{
    draws::Calls,
    gpu::{Gpu, call},
    images::{AFTER, BEFORE, Done, Executor, Part, Texture, View},
    objects::Map,
    state::{self, COLORS, Handler, State, commands, element},
    watch::{PASSES, TEXT, TEXTURES},
};
use crate::{
    Status,
    graphics::{self, stream::Args},
};
use ash::vk::{self, AccessFlags2 as Access, Format as F, Handle, ImageAspectFlags as Aspect, PipelineStageFlags2 as Stage};
use std::{
    cell::{Cell, RefCell},
    ffi::{CStr, c_char, c_void},
    ptr,
    rc::Rc,
};

/// OpenGL's names.
pub(super) mod gl {
    pub use super::super::images::gl::*;
    pub const DEPTH_BUFFER_BIT: u32 = 0x100;
    pub const STENCIL_BUFFER_BIT: u32 = 0x400;
    pub const COLOR_BUFFER_BIT: u32 = 0x4000;
    pub const COLOR: u32 = 0x1800;
    pub const DEPTH: u32 = 0x1801;
    pub const STENCIL: u32 = 0x1802;
    pub const DEPTH_STENCIL: u32 = 0x84F9;
    pub const FRAMEBUFFER: u32 = 0x8D40;
    pub const READ_FRAMEBUFFER: u32 = 0x8CA8;
    pub const DRAW_FRAMEBUFFER: u32 = 0x8CA9;
    pub const COLOR_ATTACHMENT0: u32 = 0x8CE0;
    pub const DEPTH_ATTACHMENT: u32 = 0x8D00;
    pub const STENCIL_ATTACHMENT: u32 = 0x8D20;
    pub const DEPTH_STENCIL_ATTACHMENT: u32 = 0x821A;
    pub const FRAMEBUFFER_COMPLETE: u64 = 0x8CD5;
    pub const FRAMEBUFFER_INCOMPLETE_ATTACHMENT: u64 = 0x8CD6;
    pub const FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT: u64 = 0x8CD7;
    pub const SAMPLES_PASSED: u32 = 0x8914;
    pub const ANY_SAMPLES_PASSED: u32 = 0x8C2F;
    pub const ANY_SAMPLES_PASSED_CONSERVATIVE: u32 = 0x8D6A;
    pub const TIMESTAMP: u32 = 0x8E28;
    pub const QUERY_RESULT: u32 = 0x8866;
    pub const QUERY_RESULT_AVAILABLE: u32 = 0x8867;
    pub const QUERY_RESULT_NO_WAIT: u32 = 0x9194;
    pub const SYNC_GPU_COMMANDS_COMPLETE: u32 = 0x9117;
    pub const ALREADY_SIGNALED: u64 = 0x911A;
    pub const TIMEOUT_EXPIRED: u64 = 0x911B;
    pub const CONDITION_SATISFIED: u64 = 0x911C;
    pub const WAIT_FAILED: u64 = 0x911D;
}

/* ---- what is shared with C++ (vk_gl.h) */
/// `PassState`.
#[repr(C)]
pub struct Shared {
    passes: Option<Box<Passes>>,
    /// Why the open pass is about to end; null: nothing said yet.
    reason: *const c_char,
    /// With it: what `glMemoryBarrier` was given.
    detail: u32,
    /// Passes begun in this frame, and the open one's number.
    frame_pass: u32,
    current: u32,
    frame_slot: u32,
    /// Two timestamps for each of the last frames.
    frame_times: vk::QueryPool,
    masked_clears: u64,
    /// This frame has its first.
    frame_open: bool,
}
const _: () = assert!(size_of::<Shared>() == 56);
const FRAMES: u32 = 8;
/// `AttachmentRef`: what is drawn to, or copied.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Attached {
    pub texture: *mut Texture,
    pub level: u32,
    /// Below 0: all of them.
    pub layer: i32,
}
impl Default for Attached {
    fn default() -> Self {
        Self { texture: ptr::null_mut(), level: 0, layer: -1 }
    }
}
/// A pass that begins, for what watches it.
pub struct Begin<'a> {
    pub info: *const vk::RenderingInfo<'a>,
    pub colors: *const Attached,
    pub count: u32,
    pub depth: Attached,
    pub key: *const u64,
    pub key_words: u32,
}
const _: () = assert!(size_of::<Attached>() == 16);
/* ---- what the passes keep */
#[derive(Clone, Copy)]
struct Attachment {
    texture: u32,
    level: u32,
    layer: i32,
}
const NONE: Attachment = Attachment { texture: 0, level: 0, layer: -1 };
#[derive(Clone, Copy)]
struct Framebuffer {
    colors: [Attachment; COLORS],
    depth: Attachment,
    stencil: Attachment,
    draw: [u32; COLORS],
    draw_count: u32,
    read: u32,
}
impl Default for Framebuffer {
    fn default() -> Self {
        let mut draw = [0; COLORS];
        draw[0] = gl::COLOR_ATTACHMENT0;
        Self { colors: [NONE; COLORS], depth: NONE, stencil: NONE, draw, draw_count: 1, read: gl::COLOR_ATTACHMENT0 }
    }
}
impl Framebuffer {
    /// What this name of a buffer stands for.
    fn color(&self, buffer: u32) -> Option<Attachment> {
        self.colors.get(buffer.wrapping_sub(gl::COLOR_ATTACHMENT0) as usize).copied()
    }
}
/// The passes are the same when these are: eight colours, depth, stencil, size, layers, and how many colours.
#[derive(Clone, Copy, Default, PartialEq)]
struct Key {
    words: [u64; COLORS + 5],
    count: usize,
}
impl Key {
    fn push(&mut self, word: u64) {
        self.words[self.count] = word;
        self.count += 1;
    }
}
#[derive(Clone, Copy, PartialEq)]
enum Slot {
    Free,
    Held,
    /// The GPU may still write it.
    Released,
}
/// Queries of the GPU, of one type.
#[derive(Default)]
struct Pool {
    handle: vk::QueryPool,
    free: Vec<u32>,
    /// Which serial last used a slot, and what it is now.
    slots: Vec<(u64, Slot)>,
}
const QUERIES: u32 = 4096;
#[derive(Default)]
struct Query {
    target: u32,
    active: bool,
    ended: bool,
    /// An occlusion query has one for each pass.
    slots: Vec<u32>,
    result: Option<u64>,
    serial: u64,
}
#[derive(Default)]
pub struct Passes {
    framebuffers: RefCell<Map<u32, Framebuffer>>,
    queries: RefCell<Map<u32, Query>>,
    /// The serial each one waits for.
    syncs: RefCell<Map<u64, u64>>,
    next_sync: Cell<u64>,
    /// The open pass's attachments; none: another one is to begin.
    key: Cell<Option<Key>>,
    /// Timestamps, occlusion.
    pools: [Rc<RefCell<Pool>>; 2],
    /// The occlusion query between `glBeginQuery` and `glEndQuery`.
    active: Cell<u32>,
    /// Timestamps the game asked for, and those that were not there yet.
    asked: Cell<[u64; 2]>,
}
impl Passes {
    /// # Safety
    /// The view of an executor without passes, on its thread, after `init` of its objects.
    pub unsafe fn open(v: &View) -> bool {
        // SAFETY: the caller's.
        let x = unsafe { Executor::new(v) };
        let gpu = &x.gpu;
        let passes = Box::new(Self { next_sync: Cell::new(0x5100), ..Self::default() });
        let made = |kind, count| gpu.query_pool(&vk::QueryPoolCreateInfo::default().query_type(kind).query_count(count));
        let whole = [vk::QueryType::TIMESTAMP, vk::QueryType::OCCLUSION].into_iter().zip(&passes.pools).all(|(kind, pool)| {
            made(kind, QUERIES).is_ok_and(|handle| {
                gpu.reset_queries(handle, 0, QUERIES);
                *pool.borrow_mut() = Pool { handle, free: (0..QUERIES).rev().collect(), slots: vec![(0, Slot::Free); QUERIES as usize] };
                true
            })
        });
        let mut times = vk::QueryPool::null();
        if whole {
            for (pool, name) in passes.pools.iter().zip([c"guest GL timestamp queries", c"guest GL occlusion queries"]) {
                gpu.name(pool.borrow().handle, name);
            }
            if let Ok(pool) = made(vk::QueryType::TIMESTAMP, 2 * FRAMES) {
                gpu.name(pool, c"renderer frame timestamps");
                times = pool;
            }
        }
        // SAFETY: the caller's.
        unsafe { ((*v.passing).passes, (*v.passing).frame_times) = (Some(passes), times) }
        whole
    }
    /// # Safety
    /// The view of an executor, on its thread; the GPU is idle.
    pub unsafe fn close(v: &View) {
        // SAFETY: the caller's.
        let (passes, x, times) = unsafe { ((*v.passing).passes.take(), Executor::new(v), std::mem::take(&mut (*v.passing).frame_times)) };
        if let Some(passes) = passes {
            let [timestamps, occlusion] = passes.pools.each_ref().map(|p| p.borrow().handle);
            [timestamps, times, occlusion].into_iter().for_each(|p| x.gpu.destroy_query_pool(p));
        }
    }
    /// # Safety
    /// The view of a live executor, on its thread, between `open` and `close`.
    pub unsafe fn of(v: &View) -> &Self {
        // SAFETY: the caller's; the box is in place, and only `close` takes it out.
        unsafe { (*v.passing).passes.as_deref().expect("no passes") }
    }
    /// The textures its draw buffers are, 0 for none, and how many it has.
    pub fn colors(&self, framebuffer: u32) -> Option<([u32; COLORS], u32)> {
        let f = self.framebuffer(framebuffer)?;
        Some((f.draw.map(|b| f.color(b).map_or(0, |a| a.texture)), f.draw_count))
    }
    fn framebuffer(&self, name: u32) -> Option<Framebuffer> {
        self.framebuffers.borrow().get(&name).copied()
    }
    /// The next draw begins a pass.
    fn change(&self, name: u32, f: impl FnOnce(&mut Framebuffer)) {
        if let Some(framebuffer) = self.framebuffers.borrow_mut().get_mut(&name) {
            f(framebuffer);
        }
        self.key.set(None);
    }
    fn pool(&self, target: u32) -> &Rc<RefCell<Pool>> {
        &self.pools[usize::from(target != gl::TIMESTAMP)]
    }
    fn query<T>(&self, name: u32, f: impl FnOnce(&mut Query) -> T) -> Option<T> {
        self.queries.borrow_mut().get_mut(&name).map(f)
    }
    /// The query the open pass counts for: the pool, and its last slot.
    fn counting(&self) -> Option<(vk::QueryPool, u32)> {
        let slot = self.query(self.active.get(), |q| q.slots.last().copied())??;
        Some((self.pools[1].borrow().handle, slot))
    }
}

/* ---- the open command buffer, and the pass in it */
/// What a pass's end makes visible to everything after it: sampling, copies, the next pass, the presentation.
fn written() -> vk::MemoryBarrier2<'static> {
    let tests = Stage::EARLY_FRAGMENT_TESTS | Stage::LATE_FRAGMENT_TESTS;
    let shaders = Stage::FRAGMENT_SHADER | Stage::VERTEX_SHADER | Stage::COMPUTE_SHADER;
    let writes = Access::COLOR_ATTACHMENT_WRITE | Access::DEPTH_STENCIL_ATTACHMENT_WRITE | Access::SHADER_WRITE;
    let reads = Access::SHADER_READ | Access::UNIFORM_READ | Access::COLOR_ATTACHMENT_READ | Access::DEPTH_STENCIL_ATTACHMENT_READ;
    vk::MemoryBarrier2::default()
        .src_stage_mask(Stage::COLOR_ATTACHMENT_OUTPUT | tests | Stage::FRAGMENT_SHADER)
        .src_access_mask(writes)
        .dst_stage_mask(shaders | Stage::COLOR_ATTACHMENT_OUTPUT | tests | Stage::ALL_TRANSFER)
        .dst_access_mask(writes | reads | Access::TRANSFER_READ | Access::TRANSFER_WRITE)
}
/// What the pass draws to, taken together.
struct Extent {
    size: [u32; 2],
    layers: u32,
}
impl Extent {
    fn meet(&mut self, other: &Self) {
        self.size = [self.size[0].min(other.size[0]), self.size[1].min(other.size[1])];
        self.layers = self.layers.min(other.layers);
    }
}
fn attachment(view: vk::ImageView) -> vk::RenderingAttachmentInfo<'static> {
    let info = vk::RenderingAttachmentInfo::default();
    if view == vk::ImageView::null() {
        return info;
    }
    info.image_view(view).image_layout(vk::ImageLayout::GENERAL).load_op(vk::AttachmentLoadOp::LOAD).store_op(vk::AttachmentStoreOp::STORE)
}

impl Calls<'_> {
    /// One change, or a copy of what is wanted: `f` calls nothing that comes back here.
    fn passing<T>(&self, f: impl FnOnce(&mut Shared) -> T) -> T {
        // SAFETY: `new`'s, on one thread; the passes are in a box of their own.
        f(unsafe { &mut *self.x.v.passing })
    }
    /// The number of the open pass in its frame.
    pub fn pass_number(&self) -> u32 {
        self.passing(|p| p.current)
    }
    /// How many this frame began.
    pub fn passes_begun(&self) -> u32 {
        self.passing(|p| p.frame_pass)
    }
    /// Where this frame's two timestamps are, if it has its first.
    pub fn frame_stamps(&self) -> Option<(vk::QueryPool, u32)> {
        self.passing(|p| p.frame_open.then_some((p.frame_times, p.frame_slot)))
    }
    pub fn frame_pool(&self) -> vk::QueryPool {
        self.passing(|p| p.frame_times)
    }
    /// The frame is on its way: nothing is open, and nothing bound.
    pub fn next_frame(&self) {
        self.passing(|p| {
            if std::mem::take(&mut p.frame_open) {
                p.frame_slot = (p.frame_slot + 1) % FRAMES;
            }
            p.frame_pass = 0;
        });
        self.drawing(|d| (d.cmd, d.rendering) = (vk::CommandBuffer::null(), false));
    }
    fn count_copy(&self) {
        if self.watch() & PASSES != 0 {
            self.copied_between();
        }
    }
    /// The open command buffer, null when there is none. A new one has nothing bound, and the frame's first has the time.
    pub fn cmd(&self) -> vk::CommandBuffer {
        let gpu = &self.x.gpu;
        let cmd = gpu.cmd().unwrap_or_default();
        if self.drawing(|d| d.fresh(cmd)) && cmd != vk::CommandBuffer::null() {
            let first = self.passing(|p| {
                let first = !p.frame_open && p.frame_times != vk::QueryPool::null();
                p.frame_open |= first;
                first.then_some((p.frame_times, 2 * p.frame_slot))
            });
            if let Some((pool, at)) = first {
                gpu.reset_queries(pool, at, 2);
                gpu.timestamp(cmd, Stage::TOP_OF_PIPE, pool, at);
            }
        }
        cmd
    }
    /// The open pass, if there is one, ends for this reason, unless there is one already.
    fn because(&self, reason: Option<&'static CStr>, detail: u32) {
        if let (true, Some(reason)) = (self.drawing(|d| d.rendering), reason) {
            self.passing(|p| {
                if p.reason.is_null() {
                    (p.reason, p.detail) = (reason.as_ptr(), detail);
                }
            });
        }
    }
    pub fn end_pass(&self, reason: Option<&'static CStr>) {
        if !self.drawing(|d| d.rendering) {
            return;
        }
        let (gpu, cmd, told) = (&self.x.gpu, self.drawing(|d| d.cmd), self.watch() & PASSES != 0);
        self.because(reason, 0);
        if let Some((pool, slot)) = self.p.counting() {
            call!(gpu.CmdEndQuery(cmd, pool, slot));
        }
        if told {
            self.pass_ending(cmd);
        }
        gpu.finish_rendering(cmd);
        self.drawing(|d| d.rendering = false);
        let (reason, detail) = self.passing(|p| (std::mem::replace(&mut p.reason, ptr::null()), std::mem::take(&mut p.detail)));
        if told {
            self.pass_ended(cmd, reason, detail);
        }
        gpu.counted_barrier(cmd, &[written()], &[]);
        if told {
            self.pass_visible(cmd);
        }
    }
    /// Everything so far goes to the GPU; what follows needs another command buffer.
    fn submit(&self, reason: &'static CStr) -> Done {
        self.cmd();
        self.because(Some(reason), 0);
        self.x.gpu.submit()?;
        self.drawing(|d| (d.cmd, d.rendering) = (vk::CommandBuffer::null(), false));
        Ok(())
    }
    fn texture(&self, name: u32) -> *mut Texture {
        if name == 0 { ptr::null_mut() } else { self.c.objects().address(name) }
    }
    fn attached(&self, a: Attachment) -> Attached {
        Attached { texture: self.texture(a.texture), level: a.level, layer: a.layer }
    }
    /// A copy of a texture with an image.
    fn stored(&self, t: *mut Texture) -> Option<Texture> {
        // SAFETY: a texture of this executor that lives, or null; only this thread changes it.
        unsafe { t.as_ref() }.filter(|t| t.allocated).copied()
    }
    /// What there is to draw to of it, with its format: a view, and its size.
    fn target(&self, a: &Attached, wants: impl FnOnce(&Texture) -> Option<Aspect>) -> Option<(vk::ImageView, vk::Format, Extent)> {
        let t = self.stored(a.texture)?;
        let aspect = wants(&t)?;
        if t.target == gl::TEXTURE_3D {
            self.x.note(c"attach-3d", "rendering into a 3D texture");
            return None;
        }
        let whole = a.layer < 0 && t.layers > 1;
        let layers = if whole { t.layers } else { 1 };
        let kind = if whole { vk::ImageViewType::TYPE_2D_ARRAY } else { vk::ImageViewType::TYPE_2D };
        let part = Part { level: a.level, levels: 1, layer: a.layer.max(0) as u32, layers, kind, aspect, format: t.format };
        // SAFETY: a texture of this executor, with an image.
        let view = unsafe { self.c.guest().view(a.texture, part) };
        (view != vk::ImageView::null()).then_some((view, t.format, Extent { size: level_size(&t, a.level), layers }))
    }
    /// The pass on the draw framebuffer's attachments begins, or goes on. False: there is none to draw in.
    pub fn begin(&self) -> bool {
        let cmd = self.cmd();
        if cmd == vk::CommandBuffer::null() {
            return false;
        }
        let name = self.state(|s| s.draw_framebuffer);
        let (mut colors, mut count) = ([Attached::default(); COLORS], 1);
        let (depth, stencil);
        if name == 0 {
            let whole = |texture| Attached { texture, ..Attached::default() };
            (colors[0], depth) = self.objects(|o| (whole(o.color), whole(o.depth)));
            stencil = depth;
        } else {
            let Some(f) = self.p.framebuffer(name) else {
                _ = self.x.mistake::<()>(c"draw framebuffer does not exist");
                self.drawing(|d| d.mistaken = true);
                return false;
            };
            count = f.draw_count as usize;
            for (to, buffer) in colors.iter_mut().zip(&f.draw[..count]) {
                if let Some(a) = f.color(*buffer) {
                    *to = self.attached(a);
                }
            }
            (depth, stencil) = (self.attached(f.depth), self.attached(f.stencil));
        }
        let (mut key, mut extent) = (Key::default(), Extent { size: [u32::MAX; 2], layers: u32::MAX });
        let (mut infos, mut formats) = ([vk::RenderingAttachmentInfo::default(); COLORS], [F::UNDEFINED; COLORS]);
        let mut meet = |found: Option<(vk::ImageView, vk::Format, Extent)>| {
            found.map(|(view, format, of)| {
                extent.meet(&of);
                (view, format)
            })
        };
        for (n, color) in colors[..count].iter().enumerate() {
            let (view, format) = meet(self.target(color, |_| Some(Aspect::COLOR))).unwrap_or_default();
            (infos[n], formats[n]) = (attachment(view), format);
            key.push(view.as_raw());
        }
        let depth_view = meet(self.target(&depth, |t| t.depth_format.then_some(t.aspect)));
        let stencil_view = meet(self.target(&stencil, |t| t.stencil_format.then_some(t.aspect)));
        if let Some((view, _)) = depth_view {
            key.push(view.as_raw());
        }
        if let Some((view, _)) = stencil_view {
            key.push(view.as_raw() ^ 5);
        }
        let Extent { size: [width, height], layers } = extent;
        if width == u32::MAX {
            self.x.note(c"no-attachments", "a framebuffer without attachments");
            return false;
        }
        [u64::from(width) << 32 | u64::from(height), layers.into(), count as u64].into_iter().for_each(|word| key.push(word));
        if self.drawing(|d| d.rendering) && self.p.key.get() == Some(key) {
            return true;
        }
        self.end_pass(Some(c"attachments-changed"));

        let area = vk::Rect2D { offset: vk::Offset2D::default(), extent: vk::Extent2D { width, height } };
        let [depth_info, stencil_info] = [depth_view, stencil_view].map(|v| attachment(v.unwrap_or_default().0));
        let mut info = vk::RenderingInfo::default().render_area(area).layer_count(layers).color_attachments(&infos[..count]);
        if count == 0 {
            info.p_color_attachments = ptr::null();
        }
        if depth_view.is_some() {
            info = info.depth_attachment(&depth_info);
        }
        if stencil_view.is_some() {
            info = info.stencil_attachment(&stencil_info);
        }
        let told = self.watch() & PASSES != 0;
        let what = Begin {
            info: &info,
            colors: colors.as_ptr(),
            count: count as u32,
            depth: if depth_view.is_some() { depth } else { Attached::default() },
            key: key.words.as_ptr(),
            key_words: key.count as u32,
        };
        if told {
            self.pass_opening(cmd, &what);
        }
        self.x.gpu.begin_rendering(cmd, &info);
        self.passing(|p| {
            p.current = p.frame_pass;
            p.frame_pass += 1;
        });
        self.p.key.set(Some(key));
        let format = |v: Option<(vk::ImageView, vk::Format)>| v.unwrap_or_default().1;
        self.drawing(|d| d.on([width, height], layers, count as u32, formats, format(depth_view), format(stencil_view)));
        if told {
            self.pass_opened(cmd, &what);
        }
        _ = self.count_samples(cmd);
        true
    }

    /* ---- clears */
    fn clear(&self, colors: Option<Colors>, depth: Option<f32>, stencil: Option<i32>) -> Done {
        if !self.begin() {
            return self.failure();
        }
        let pass = self.drawing(|d| d.pass());
        let (masks, depth_write, stencil_write, scissor) =
            self.state(|s| (s.blend.map(|b| b.mask), s.depth_write, s.stencil[0].write & 0xFF, s.scissor_test.then_some(s.scissor)));
        let mut list = [vk::ClearAttachment::default(); COLORS + 1];
        let (mut count, mut defined) = (0, 0);
        for (n, format) in pass.colors.iter().enumerate().take(pass.count as usize) {
            defined += usize::from(*format != F::UNDEFINED);
            let Some(c) = colors.filter(|c| c.only.is_none_or(|only| only == n as u32) && *format != F::UNDEFINED && masks[n] != 0) else { continue };
            if masks[n] != 0xF {
                self.passing(|p| p.masked_clears += 1);
                let text = format!("a colour clear with a partial colour mask (0x{:x}): not supported by this executor", masks[n]);
                return self.refuse(c"masked-clear", &text);
            }
            let clear_value = vk::ClearValue { color: vk::ClearColorValue { uint32: c.value } };
            list[count] = vk::ClearAttachment { aspect_mask: Aspect::COLOR, color_attachment: n as u32, clear_value };
            count += 1;
        }
        let cleared = count;
        let (mut aspect, mut value) = (Aspect::empty(), vk::ClearDepthStencilValue::default());
        if let Some(depth) = depth.filter(|_| pass.depth != F::UNDEFINED && depth_write) {
            aspect |= Aspect::DEPTH;
            /* what is not a number is 0 */
            value.depth = if depth > 0.0 { depth.min(1.0) } else { 0.0 };
        }
        if let Some(stencil) = stencil.filter(|_| pass.stencil != F::UNDEFINED && stencil_write != 0) {
            if stencil_write != 0xFF {
                return self.refuse(c"masked-stencil", "stencil clear with a partial write mask");
            }
            aspect |= Aspect::STENCIL;
            value.stencil = stencil as u32 & 0xFF;
        }
        if !aspect.is_empty() {
            /* the whole of the union, in numbers */
            let clear_value = vk::ClearValue { color: vk::ClearColorValue { uint32: [value.depth.to_bits(), value.stencil, 0, 0] } };
            list[count] = vk::ClearAttachment { aspect_mask: aspect, color_attachment: 0, clear_value };
            count += 1;
        }
        if count == 0 {
            return Ok(());
        }
        let mut rect = vk::Rect2D { offset: vk::Offset2D::default(), extent: vk::Extent2D { width: pass.size[0], height: pass.size[1] } };
        if let Some([x, y, w, h]) = scissor {
            let (left, bottom) = (x.max(0), y.max(0));
            let (right, top) = (x.wrapping_add(w).min(pass.size[0] as i32), y.wrapping_add(h).min(pass.size[1] as i32));
            if right <= left || top <= bottom {
                return Ok(());
            }
            rect = vk::Rect2D {
                offset: vk::Offset2D { x: left, y: bottom },
                extent: vk::Extent2D { width: (right - left) as u32, height: (top - bottom) as u32 },
            };
        }
        if self.watch() & PASSES != 0 {
            self.pass_cleared(defined != 0 && cleared == defined, aspect.contains(Aspect::DEPTH), rect);
        }
        let gpu = &self.x.gpu;
        let area = vk::ClearRect { rect, base_array_layer: 0, layer_count: pass.layers };
        call!(gpu.CmdClearAttachments(pass.cmd, count as u32, list.as_ptr(), 1, &area));
        Ok(())
    }
    /// `glClearBufferfv`.
    ///
    /// # Safety
    /// The game's value is there, or it is null: four numbers of a colour, one of a depth.
    unsafe fn clear_floats(&self, buffer: u32, only: i32, value: *const u32) -> Done {
        // SAFETY: the caller's.
        unsafe {
            match buffer {
                _ if value.is_null() => self.x.mistake(c"glClearBufferfv data"),
                gl::COLOR => self.clear(Some(Colors::one(only, value)), None, None),
                gl::DEPTH => self.clear(None, Some(f32::from_bits(value.read_unaligned())), None),
                _ => self.x.mistake(c"glClearBufferfv buffer"),
            }
        }
    }
    /// Clears another framebuffer than the bound one.
    fn elsewhere(&self, framebuffer: u32, clear: impl FnOnce() -> Done) -> Done {
        let bind = |name| self.c.with(|e| std::mem::replace(&mut e.state.draw_framebuffer, name));
        let bound = bind(framebuffer);
        let done = clear();
        bind(bound);
        done
    }

    /* ---- copies between images */
    /// Out of the pass, to copy: what was written before is there. `copied` after it.
    fn copying(&self, reason: &'static CStr) -> vk::CommandBuffer {
        let cmd = self.cmd();
        self.end_pass(Some(reason));
        self.x.gpu.barrier(BEFORE[0], BEFORE[1]);
        cmd
    }
    fn copied(&self) -> Done {
        self.x.gpu.barrier(AFTER[0], AFTER[1]);
        Ok(())
    }
    /// Depth between two depth formats: `vkCmdCopyImage` wants the same, so it goes through a buffer, which takes any two whose
    /// depth has the same size.
    fn copy_depth(&self, cmd: vk::CommandBuffer, (from, from_format): (vk::Image, F), (to, to_format): (vk::Image, F), what: &vk::ImageCopy) -> Done {
        let texel = |f| if matches!(f, F::D16_UNORM | F::D16_UNORM_S8_UINT) { 2 } else { 4 };
        if texel(from_format) != texel(to_format) {
            let text = format!("depth copy between formats {} and {} (different texel sizes)", from_format.as_raw(), to_format.as_raw());
            return self.refuse(c"copy-depth", &text);
        }
        let (gpu, size) = (&self.x.gpu, what.extent);
        let bytes = [size.height, size.depth, what.src_subresource.layer_count, texel(from_format)]
            .iter()
            .fold(u64::from(size.width), |n, by| n.wrapping_mul((*by).into()));
        let Ok(room) = gpu.staging(bytes, 16) else { return self.refuse(c"copy-depth", "no staging space for a depth copy") };
        let part = |of: vk::ImageSubresourceLayers, image_offset| vk::BufferImageCopy {
            buffer_offset: room.offset,
            image_subresource: vk::ImageSubresourceLayers { aspect_mask: Aspect::DEPTH, ..of },
            image_offset,
            image_extent: size,
            ..Default::default()
        };
        let general = vk::ImageLayout::GENERAL;
        call!(gpu.CmdCopyImageToBuffer(cmd, from, general, room.buffer, 1, &part(what.src_subresource, what.src_offset)));
        gpu.barrier((Stage::COPY, Access::TRANSFER_WRITE), (Stage::COPY, Access::TRANSFER_READ));
        call!(gpu.CmdCopyBufferToImage(cmd, room.buffer, to, general, 1, &part(what.dst_subresource, what.dst_offset)));
        self.x.stats(|s| s.image_copies += 1);
        Ok(())
    }
    /// The image a framebuffer has there; none without one.
    fn image_of(
        &self,
        framebuffer: u32,
        which: impl FnOnce(&Framebuffer) -> Option<Attachment>,
        own: impl FnOnce(&super::objects::Shared) -> *mut Texture,
    ) -> Option<Source> {
        let a = if framebuffer == 0 {
            Attached { texture: self.objects(own), ..Attached::default() }
        } else {
            self.attached(which(&self.p.framebuffer(framebuffer)?)?)
        };
        let of = self.stored(a.texture)?;
        Some(Source { image: root(&of), level: of.first_level + a.level, layer: of.first_layer + a.layer.max(0) as u32, of })
    }
    fn blit(&self, from: [i32; 4], to: [i32; 4], mask: u32, filter: u32) -> Done {
        let cmd = self.cmd();
        self.end_pass(Some(c"blit"));
        self.count_copy();
        let (read, draw, scissor) = self.state(|s| (s.read_framebuffer, s.draw_framebuffer, s.scissor_test));
        if self.watch() & TEXT != 0 {
            let corners = |[a, b, c, d]: [i32; 4]| format!("({a},{b})-({c},{d})");
            let text = format!("blit read fb {read} -> draw fb {draw} mask 0x{mask:x} {} -> {}", corners(from), corners(to));
            self.text(&text);
        }
        if scissor {
            self.x.note(c"blit-scissor", "glBlitFramebuffer with the scissor test enabled (scissor not applied to the blit)");
        }
        let gpu = &self.x.gpu;
        gpu.barrier(BEFORE[0], BEFORE[1]);
        let corners = |[a, b, c, d]: [i32; 4]| [vk::Offset3D { x: a, y: b, z: 0 }, vk::Offset3D { x: c, y: d, z: 1 }];
        let empty = |[a, b, c, d]: [i32; 4]| a == c || b == d;
        let stretch = |s: &Source, d: &Source, aspect, filter| {
            if empty(from) || empty(to) {
                return;
            }
            let (src_subresource, dst_subresource) = (s.part(aspect), d.part(aspect));
            let region = vk::ImageBlit { src_subresource, src_offsets: corners(from), dst_subresource, dst_offsets: corners(to) };
            let general = vk::ImageLayout::GENERAL;
            call!(gpu.CmdBlitImage(cmd, s.image.0, general, d.image.0, general, 1, &region, filter));
        };
        if mask & gl::COLOR_BUFFER_BIT != 0 {
            let Some(source) = self.image_of(read, |f| f.color(f.read), |o| o.color) else { return self.x.mistake(c"blit without a read colour buffer") };
            let filter = if filter == gl::LINEAR { vk::Filter::LINEAR } else { vk::Filter::NEAREST };
            let count = if draw == 0 { 1 } else { self.p.framebuffer(draw).map_or(1, |f| f.draw_count as usize) };
            for n in 0..count {
                if let Some(target) = self.image_of(draw, |f| f.color(f.draw[n]), |o| o.color) {
                    stretch(&source, &target, Aspect::COLOR, filter);
                }
            }
        }
        let depth_of = |framebuffer| self.image_of(framebuffer, |f| Some(if f.depth.texture != 0 { f.depth } else { f.stencil }), |o| o.depth);
        if mask & (gl::DEPTH_BUFFER_BIT | gl::STENCIL_BUFFER_BIT) != 0
            && let (Some(s), Some(d)) = (depth_of(read), depth_of(draw))
        {
            let mut aspect = Aspect::empty();
            if mask & gl::DEPTH_BUFFER_BIT != 0 && s.of.depth_format && d.of.depth_format {
                aspect |= Aspect::DEPTH;
            }
            if mask & gl::STENCIL_BUFFER_BIT != 0 && s.of.stencil_format && d.of.stencil_format {
                aspect |= Aspect::STENCIL;
            }
            if aspect.is_empty() {
            } else if s.of.format == d.of.format {
                stretch(&s, &d, aspect, vk::Filter::NEAREST);
            } else {
                /* Vulkan blits between the same depth formats only: an unscaled region that is not turned over is a copy */
                let size = |[a, b, c, d]: [i32; 4]| [c.wrapping_sub(a), d.wrapping_sub(b)];
                let [width, height] = size(from);
                if aspect != Aspect::DEPTH || size(to) != [width, height] || from[2] <= from[0] || from[3] <= from[1] {
                    let text = format!("a scaled or stencil blit between different depth formats (0x{:x} -> 0x{:x})", s.of.internal, d.of.internal);
                    return self.refuse(c"blit-depth", &text);
                }
                let region = vk::ImageCopy {
                    src_subresource: s.part(aspect),
                    src_offset: corners(from)[0],
                    dst_subresource: d.part(aspect),
                    dst_offset: corners(to)[0],
                    extent: vk::Extent3D { width: width as u32, height: height as u32, depth: 1 },
                };
                self.copy_depth(cmd, s.image, d.image, &region)?;
            }
        }
        self.copied()
    }
    /// `glCopyImageSubData`: from and to are a texture, a level and a place.
    fn copy_image(&self, from: (u32, u32, [i32; 3]), to: (u32, u32, [i32; 3]), [width, height, depth]: [u32; 3]) -> Done {
        let (Some(s), Some(d)) = (self.stored(self.texture(from.0)), self.stored(self.texture(to.0))) else {
            return self.x.mistake(c"glCopyImageSubData objects");
        };
        let (gpu, cmd) = (&self.x.gpu, self.copying(c"transfer"));
        self.count_copy();
        /* the third number is a layer, or a depth */
        let place = |t: &Texture, level: u32, [x, y, z]: [i32; 3]| {
            let layered = t.target != gl::TEXTURE_3D && t.layers > 1;
            let (layer, z, layer_count) = if layered { (z as u32, 0, depth) } else { (0, z, 1) };
            let (mip_level, base_array_layer) = (t.first_level.wrapping_add(level), t.first_layer.wrapping_add(layer));
            (vk::ImageSubresourceLayers { aspect_mask: t.aspect, mip_level, base_array_layer, layer_count }, vk::Offset3D { x, y, z }, layered)
        };
        let ((src_subresource, src_offset, layered), (dst_subresource, dst_offset, _)) = (place(&s, from.1, from.2), place(&d, to.1, to.2));
        let extent = vk::Extent3D { width, height, depth: if layered { 1 } else { depth } };
        let region = vk::ImageCopy { src_subresource, src_offset, dst_subresource, dst_offset, extent };
        let (from, to) = (root(&s), root(&d));
        if from.1 != to.1 && (s.aspect & d.aspect).contains(Aspect::DEPTH) {
            self.copy_depth(cmd, from, to, &region)?;
        } else {
            let general = vk::ImageLayout::GENERAL;
            call!(gpu.CmdCopyImage(cmd, from.0, general, to.0, general, 1, &region));
            self.x.stats(|s| s.image_copies += 1);
        }
        self.copied()
    }
    /// # Safety
    /// The game's value is there, of this type, or it is null.
    unsafe fn clear_texture(&self, name: u32, level: u32, format: u32, kind: u32, value: *const u8) -> Done {
        let Some(t) = self.stored(self.texture(name)) else { return self.x.mistake(c"clear of a texture without storage") };
        let (gpu, cmd, general) = (&self.x.gpu, self.copying(c"transfer"), vk::ImageLayout::GENERAL);
        let (base_mip_level, image) = (t.first_level.wrapping_add(level), root(&t).0);
        let range = vk::ImageSubresourceRange { aspect_mask: t.aspect, base_mip_level, level_count: 1, base_array_layer: t.first_layer, layer_count: t.layers };
        // SAFETY: the caller's.
        let word = |n: usize| unsafe { value.cast::<u32>().add(n).read_unaligned() };
        if t.depth_format || t.stencil_format {
            let depth = if !value.is_null() && kind == gl::FLOAT { f32::from_bits(word(0)) } else { 0.0 };
            call!(gpu.CmdClearDepthStencilImage(cmd, image, general, &vk::ClearDepthStencilValue { depth, stencil: 0 }, 1, &range));
            return self.copied();
        }
        let mut color = [0; 4];
        if !value.is_null() {
            let count = match format {
                gl::RED | gl::RED_INTEGER => 1,
                gl::RG | gl::RG_INTEGER => 2,
                gl::RGB => 3,
                _ => 4,
            };
            for (n, to) in color[..count].iter_mut().enumerate() {
                *to = match kind {
                    gl::FLOAT | gl::INT | gl::UNSIGNED_INT => word(n),
                    // SAFETY: the caller's.
                    gl::UNSIGNED_BYTE => (f32::from(unsafe { value.add(n).read() }) / 255.0).to_bits(),
                    _ => return self.refuse(c"clear-type", &format!("glClearTexImage type 0x{kind:x}")),
                };
            }
            if count < 4 && ![gl::INT, gl::UNSIGNED_INT].contains(&kind) {
                color[3] = 1f32.to_bits();
            }
        }
        call!(gpu.CmdClearColorImage(cmd, image, general, &vk::ClearColorValue { uint32: color }, 1, &range));
        self.copied()
    }
    /// Each level is made of the one before it.
    fn make_levels(&self, name: u32) -> Done {
        let Some(t) = self.stored(self.texture(name)).filter(|t| t.root.is_null()) else { return self.x.mistake(c"mipmap generation target") };
        let (gpu, cmd, general) = (&self.x.gpu, self.cmd(), vk::ImageLayout::GENERAL);
        self.end_pass(Some(c"transfer"));
        let part = |mip_level| vk::ImageSubresourceLayers { aspect_mask: t.aspect, mip_level, base_array_layer: 0, layer_count: t.layers };
        let corners = |level| {
            let [x, y] = level_size(&t, level).map(|n| n as i32);
            [vk::Offset3D::default(), vk::Offset3D { x, y, z: shrunk(t.depth, level) as i32 }]
        };
        for level in t.base_level.wrapping_add(1)..t.levels.min(t.max_level.saturating_add(1)) {
            gpu.barrier(BEFORE[0], BEFORE[1]);
            let region =
                vk::ImageBlit { src_subresource: part(level - 1), src_offsets: corners(level - 1), dst_subresource: part(level), dst_offsets: corners(level) };
            call!(gpu.CmdBlitImage(cmd, t.image, general, t.image, general, 1, &region, vk::Filter::LINEAR));
        }
        self.copied()
    }
    fn allocate(&self, name: u32, levels: u32, internal: u32, size: [u32; 3]) -> Done {
        let texture = self.c.objects().address(name);
        // SAFETY: a texture of this executor that lives, or null.
        let Some(allocated) = unsafe { texture.as_ref() }.map(|t| t.allocated) else { return self.x.mistake(c"storage for an unknown texture") };
        if !allocated && self.watch() & TEXTURES != 0 {
            // SAFETY: as above.
            self.texture_stored(unsafe { &*texture }, levels, internal, size);
        }
        // SAFETY: a texture of this executor.
        unsafe { self.c.guest().storage(texture, levels, internal, size) }
    }

    /* ---- framebuffers */
    fn attach(&self, name: u32, point: u32, a: Attachment) -> Done {
        if self.p.framebuffer(name).is_none() {
            return self.x.mistake(c"attachment to an unknown framebuffer");
        }
        if name == self.state(|s| s.draw_framebuffer) {
            self.end_pass(Some(c"attachment-changed"));
        }
        let color = point.wrapping_sub(gl::COLOR_ATTACHMENT0) as usize;
        match point {
            _ if color < COLORS => self.p.change(name, |f| f.colors[color] = a),
            gl::DEPTH_ATTACHMENT => self.p.change(name, |f| f.depth = a),
            gl::STENCIL_ATTACHMENT => self.p.change(name, |f| f.stencil = a),
            gl::DEPTH_STENCIL_ATTACHMENT => self.p.change(name, |f| (f.depth, f.stencil) = (a, a)),
            _ => return self.x.mistake(c"unknown framebuffer attachment point"),
        }
        Ok(())
    }
    /// Those past the list are none.
    ///
    /// # Safety
    /// The game's list has `count` names, or is null.
    unsafe fn draw_to(&self, name: u32, count: usize, list: *const u32) {
        // SAFETY: the caller's.
        let draw = std::array::from_fn(|n| if n < count && !list.is_null() { unsafe { element(list, n) } } else { 0 });
        self.p.change(name, |f| (f.draw, f.draw_count) = (draw, count as u32));
    }
    /// Complete: each of its images is there, and it has one at least.
    fn status(&self, name: u32) -> Done<u64> {
        if name == 0 {
            return Ok(gl::FRAMEBUFFER_COMPLETE);
        }
        let Some(f) = self.p.framebuffer(name) else { return self.x.mistake(c"status of an unknown framebuffer") };
        let mut has = f.colors.iter().chain([&f.depth, &f.stencil]).filter(|a| a.texture != 0).peekable();
        if has.peek().is_none() {
            return Ok(gl::FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
        }
        let whole = has.all(|a| self.stored(self.texture(a.texture)).is_some_and(|t| a.level < t.levels));
        Ok(if whole { gl::FRAMEBUFFER_COMPLETE } else { gl::FRAMEBUFFER_INCOMPLETE_ATTACHMENT })
    }

    /* ---- queries */
    /// One the GPU is done with, for the commands being recorded.
    fn take_slot(&self, pool: &RefCell<Pool>) -> Option<u32> {
        let gpu = &self.x.gpu;
        /* what is released comes back here */
        gpu.poll();
        let taken = pool.borrow_mut().free.pop();
        let Some(slot) = taken else {
            self.x.note(c"queries", "query pool exhausted");
            return None;
        };
        let (handle, (busy, was)) = (pool.borrow().handle, pool.borrow().slots[slot as usize]);
        if busy > gpu.completed() {
            self.x.note(c"queries", &format!("query slot {slot} reset before serial {busy} completed (completed {})", gpu.completed()));
        }
        if was != Slot::Free {
            self.x.note(c"queries", &format!("query slot {slot} allocated in state {}", was as u32));
        }
        gpu.reset_queries(handle, slot, 1);
        pool.borrow_mut().slots[slot as usize] = (gpu.recording_serial(), Slot::Held);
        Some(slot)
    }
    fn release(&self, pool: &Rc<RefCell<Pool>>, slots: Vec<u32>) {
        if slots.is_empty() {
            return;
        }
        slots.iter().for_each(|s| pool.borrow_mut().slots[*s as usize].1 = Slot::Released);
        let pool = pool.clone();
        self.x.gpu.defer(move |_: &Gpu| {
            let mut pool = pool.borrow_mut();
            for slot in slots {
                pool.slots[slot as usize].1 = Slot::Free;
                pool.free.push(slot);
            }
        });
    }
    /// The active occlusion query counts in the open pass too.
    fn count_samples(&self, cmd: vk::CommandBuffer) -> Option<()> {
        let (gpu, active, pool) = (&self.x.gpu, self.p.active.get(), &self.p.pools[1]);
        self.p.query(active, |_| ())?;
        let slot = self.take_slot(pool)?;
        self.p.query(active, |q| q.slots.push(slot));
        let precise = if self.x.v.can & super::programs::PRECISE_OCCLUSION != 0 { vk::QueryControlFlags::PRECISE } else { vk::QueryControlFlags::empty() };
        let handle = pool.borrow().handle;
        call!(gpu.CmdBeginQuery(cmd, handle, slot, precise));
        Some(())
    }
    /// What it had is of no use. None: there is no such query, or it is active.
    fn renew(&self, name: u32) -> Option<bool> {
        let (target, active) = self.p.query(name, |q| (q.target, q.active))?;
        if !active {
            let slots = self.p.query(name, |q| std::mem::take(&mut q.slots))?;
            self.release(self.p.pool(target), slots);
        }
        Some(!active)
    }
    fn time_now(&self, name: u32, target: u32) -> Done {
        if target != gl::TIMESTAMP {
            return self.x.mistake(c"glQueryCounter target");
        }
        match self.renew(name) {
            None => return self.x.mistake(c"glQueryCounter object"),
            Some(false) => return self.x.mistake(c"timestamp into an active query"),
            Some(true) => {}
        }
        let (gpu, cmd, pool) = (&self.x.gpu, self.cmd(), &self.p.pools[0]);
        let slot = self.take_slot(pool).ok_or(Status::Unavailable)?;
        gpu.timestamp(cmd, Stage::ALL_COMMANDS, pool.borrow().handle, slot);
        let serial = gpu.recording_serial();
        self.p.query(name, |q| *q = Query { target, active: false, ended: true, slots: vec![slot], result: None, serial });
        Ok(())
    }
    fn begin_query(&self, target: u32, name: u32) -> Done {
        if ![gl::SAMPLES_PASSED, gl::ANY_SAMPLES_PASSED, gl::ANY_SAMPLES_PASSED_CONSERVATIVE].contains(&target) {
            return self.refuse(c"query-target", &format!("query target 0x{target:x}"));
        }
        if self.p.query(name, |_| ()).is_none() {
            return self.x.mistake(c"glBeginQuery object");
        }
        if self.p.active.get() != 0 {
            return self.x.mistake(c"two occlusion queries active");
        }
        self.renew(name);
        self.p.query(name, |q| *q = Query { target, active: true, serial: q.serial, ..Query::default() });
        self.p.active.set(name);
        if let (true, cmd) = self.drawing(|d| (d.rendering, d.cmd)) {
            self.count_samples(cmd).ok_or(Status::Unavailable)?;
        }
        Ok(())
    }
    fn end_query(&self) -> Done {
        let active = self.p.active.get();
        if active == 0 {
            return self.x.mistake(c"glEndQuery without an active query");
        }
        let gpu = &self.x.gpu;
        if let ((true, cmd), Some((pool, slot))) = (self.drawing(|d| (d.rendering, d.cmd)), self.p.counting()) {
            call!(gpu.CmdEndQuery(cmd, pool, slot));
        }
        self.p.query(active, |q| (q.active, q.ended, q.serial) = (false, true, gpu.recording_serial()));
        self.p.active.set(0);
        Ok(())
    }
    /// The query's result, if it is there; `wait`: it will be.
    fn result(&self, name: u32, wait: bool) -> Done<Option<u64>> {
        let gpu = &self.x.gpu;
        let Some((known, over, target, serial)) = self.p.query(name, |q| (q.result, q.ended && !q.active, q.target, q.serial)) else { return Ok(None) };
        if known.is_some() || !over {
            return Ok(known);
        }
        gpu.poll();
        // SAFETY: the device's, on its thread.
        let submitted = || unsafe { *self.x.v.submitted };
        if target == gl::TIMESTAMP {
            /* how often one is not there yet when the game asks without waiting */
            let [asked, pending] = self.p.asked.get();
            let [asked, pending] = [asked + 1, pending + u64::from(serial > gpu.completed())];
            self.p.asked.set([asked, pending]);
            if asked == 64 || asked == 4096 || asked.is_multiple_of(65536) {
                let (completed, recording) = (gpu.completed(), submitted());
                let text =
                    format!("timestamp results asked {asked} times, {pending} still pending (serial {serial}, completed {completed}, recording {recording})");
                self.x.note(c"query", &text);
            }
        }
        if serial > gpu.completed() {
            if !wait {
                return Ok(None);
            }
            if serial > submitted() {
                self.because(Some(c"query-wait"), 0);
                gpu.submit()?;
            }
            gpu.wait_for(serial)?;
        }
        let pool = self.p.pool(target).borrow().handle;
        let slots = self.p.query(name, |q| q.slots.clone()).unwrap_or_default();
        let mut sum = 0u64;
        for slot in slots {
            let mut value = 0u64;
            let answer = call!(gpu.GetQueryPoolResults(gpu.device, pool, slot, 1, 8, ptr::from_mut(&mut value).cast(), 8, vk::QueryResultFlags::TYPE_64));
            if answer != vk::Result::SUCCESS {
                let kind = if target == gl::TIMESTAMP { "timestamp" } else { "occlusion" };
                self.x.note(c"query", &format!("GetQueryPoolResults {} for a completed {kind} query (slot {slot})", answer.as_raw()));
                return Ok(None);
            }
            sum = sum.wrapping_add(value);
        }
        let result = match target {
            gl::TIMESTAMP => (sum as f64 * f64::from(gpu.timestamp_period)) as u64,
            gl::ANY_SAMPLES_PASSED | gl::ANY_SAMPLES_PASSED_CONSERVATIVE => u64::from(sum != 0),
            _ => sum,
        };
        self.p.query(name, |q| q.result = Some(result));
        Ok(Some(result))
    }
    /// What every query that was begun answers now, without waiting.
    pub fn answers(&self) -> Vec<(u32, Option<u64>)> {
        let mut begun: Vec<u32> = self.p.queries.borrow().iter().filter(|(_, q)| q.active || q.ended).map(|(&name, _)| name).collect();
        begun.sort_unstable();
        begun.into_iter().map(|name| (name, self.result(name, false).ok().flatten())).collect()
    }
    /// # Safety
    /// Room for the answer: 64 bits when it is `wide`, else 32; or null.
    unsafe fn answer(&self, name: u32, what: u32, out: *mut c_void, wide: bool) -> Done {
        if out.is_null() || self.p.query(name, |_| ()).is_none() {
            return self.x.mistake(c"query result of an unknown query");
        }
        let result = self.result(name, what == gl::QUERY_RESULT)?;
        let value = match what {
            gl::QUERY_RESULT_AVAILABLE => Some(result.is_some().into()),
            gl::QUERY_RESULT | gl::QUERY_RESULT_NO_WAIT => result,
            _ => return self.x.mistake(c"query result pname"),
        };
        if let Some(value) = value {
            // SAFETY: the caller's.
            unsafe { if wide { out.cast::<u64>().write_unaligned(value) } else { out.cast::<u32>().write_unaligned(value.min(u32::MAX.into()) as u32) } }
        }
        Ok(())
    }

    /* ---- barriers and syncs */
    fn memory_barrier(&self, detail: u32) -> Done {
        self.cmd();
        self.because(Some(c"memory-barrier"), detail);
        self.end_pass(None);
        self.x.gpu.barrier((Stage::ALL_COMMANDS, Access::MEMORY_WRITE), (Stage::ALL_COMMANDS, Access::MEMORY_READ | Access::MEMORY_WRITE));
        Ok(())
    }
    fn wait_sync(&self, sync: u64, timeout: u64) -> Done<u64> {
        let serial = self.p.syncs.borrow().get(&sync).copied();
        let Some(serial) = serial else {
            self.x.mistake::<()>(c"glClientWaitSync on an unknown sync")?;
            return Ok(gl::WAIT_FAILED);
        };
        let gpu = &self.x.gpu;
        gpu.poll();
        if serial <= gpu.completed() {
            return Ok(gl::ALREADY_SIGNALED);
        }
        if timeout == 0 {
            return Ok(gl::TIMEOUT_EXPIRED);
        }
        Ok(if gpu.wait_within(serial, timeout)? { gl::CONDITION_SATISFIED } else { gl::TIMEOUT_EXPIRED })
    }
}
/// A colour to clear to, as bits, and the only draw buffer that is meant, if one is.
#[derive(Clone, Copy)]
struct Colors {
    only: Option<u32>,
    value: [u32; 4],
}
impl Colors {
    /// # Safety
    /// Four numbers of the game's.
    unsafe fn one(only: i32, value: *const u32) -> Self {
        // SAFETY: the caller's.
        Self { only: u32::try_from(only).ok(), value: unsafe { value.cast::<[u32; 4]>().read_unaligned() } }
    }
}
/// A level and layer of an image, to copy from or to.
struct Source {
    of: Texture,
    image: (vk::Image, F),
    level: u32,
    layer: u32,
}
impl Source {
    fn part(&self, aspect_mask: Aspect) -> vk::ImageSubresourceLayers {
        vk::ImageSubresourceLayers { aspect_mask, mip_level: self.level, base_array_layer: self.layer, layer_count: 1 }
    }
}
/// The image itself, which a texture view has from another texture, and its format.
pub fn root(t: &Texture) -> (vk::Image, F) {
    // SAFETY: the texture with the image lives as long as its views do; on their thread.
    let of = unsafe { t.root.as_ref() }.unwrap_or(t);
    (of.image, of.format)
}
fn shrunk(size: u32, level: u32) -> u32 {
    size.checked_shr(level).unwrap_or(0).max(1)
}
pub fn level_size(t: &Texture, level: u32) -> [u32; 2] {
    [shrunk(t.width, level), shrunk(t.height, level)]
}
/// # Safety
/// A list of the game's with `count` names, or null.
unsafe fn list<'a>(count: i32, from: *const u32) -> impl Iterator<Item = u32> + use<'a> {
    // SAFETY: the caller's.
    (0..if from.is_null() { 0 } else { count.max(0) as usize }).map(move |n| unsafe { element(from, n) })
}

type Host = state::Shared;
commands! { Host:
    glTextureStorage2D = |c, a, _r| c.allocate(a.u(0), a.u(1), a.u(2), [a.u(3), a.u(4), 1]);
    glTextureStorage3D = |c, a, _r| c.allocate(a.u(0), a.u(1), a.u(2), [a.u(3), a.u(4), a.u(5)]);
    glClearTexImage = |c, a, _r| c.clear_texture(a.u(0), a.u(1), a.u(2), a.u(3), a.at(4));
    glCopyImageSubData = |c, a, _r| {
        let place = |n| [a.int(n), a.int(n + 1), a.int(n + 2)];
        c.copy_image((a.u(0), a.u(2), place(3)), (a.u(6), a.u(8), place(9)), [a.u(12), a.u(13), a.u(14)])
    };
    glCopyNamedBufferSubData = |c, a, _r| {
        // SAFETY: the device's, on its thread.
        match unsafe { graphics::ffi::fgo_buffer_copy(c.x.v.device, a.u(0), a.i[2], a.u(1), a.i[3], a.i[4]) } {
            0 => Ok(()),
            _ => c.x.mistake(c"glCopyNamedBufferSubData"),
        }
    };
    glNamedBufferSubData = |c, a, _r| {
        // SAFETY: the device's, on its thread; the command's bytes, which the queue copied or the game holds.
        match unsafe { graphics::ffi::fgo_buffer_write(c.x.v.device, a.u(0), a.i[1], a.at(3), a.i[2]) } {
            0 => Ok(()),
            _ => c.x.mistake(c"glNamedBufferSubData"),
        }
    };
    glGenerateTextureMipmap = |c, a, _r| c.make_levels(a.u(0));
    /* framebuffers */
    glCreateFramebuffers = |c, a, _r| {
        c.c.new_names(a.int(0), a.at(1), c"glCreateFramebuffers arguments", |name| {
            c.p.framebuffers.borrow_mut().insert(name, Framebuffer::default());
            c.x.stats(|s| s.targets += 1);
        })
    };
    glDeleteFramebuffers = |c, a, _r| {
        for name in list(a.int(0), a.at(1)) {
            if c.state(|s| s.draw_framebuffer) == name {
                c.end_pass(None);
                c.c.with(|e| e.state.draw_framebuffer = 0);
            }
            c.c.with(|e| {
                if e.state.read_framebuffer == name {
                    e.state.read_framebuffer = 0;
                }
            });
            c.p.framebuffers.borrow_mut().remove(&name);
        }
        Ok(())
    };
    glIsFramebuffer = |c, a, r| {
        *r = c.p.framebuffer(a.u(0)).is_some().into();
        Ok(())
    };
    glNamedFramebufferTexture = |c, a, _r| c.attach(a.u(0), a.u(1), Attachment { texture: a.u(2), level: a.u(3), layer: -1 });
    glNamedFramebufferTextureLayer = |c, a, _r| c.attach(a.u(0), a.u(1), Attachment { texture: a.u(2), level: a.u(3), layer: a.int(4) });
    glNamedFramebufferDrawBuffers = |c, a, _r| {
        let (name, count, list) = (a.u(0), a.u(1) as usize, a.at::<u32>(2));
        if c.p.framebuffer(name).is_none() || count > COLORS || count != 0 && list.is_null() {
            return c.x.mistake(c"glNamedFramebufferDrawBuffers");
        }
        if name == c.state(|s| s.draw_framebuffer) {
            c.end_pass(Some(c"draw-buffers"));
        }
        c.draw_to(name, count, list);
        Ok(())
    };
    glDrawBuffers = |c, a, _r| {
        let (name, count) = (c.state(|s| s.draw_framebuffer), a.u(0) as usize);
        if name == 0 {
            return Ok(());
        }
        if c.p.framebuffer(name).is_none() || count > COLORS {
            return c.x.mistake(c"glDrawBuffers");
        }
        c.end_pass(Some(c"draw-buffers"));
        c.draw_to(name, count, a.at(1));
        Ok(())
    };
    glReadBuffer = |c, a, _r| {
        let name = c.state(|s| s.read_framebuffer);
        if let Some(f) = c.p.framebuffers.borrow_mut().get_mut(&name) {
            f.read = a.u(0);
        }
        Ok(())
    };
    glCheckNamedFramebufferStatus = |c, a, r| {
        *r = c.status(a.u(0))?;
        Ok(())
    };
    glBindFramebuffer = |c, a, _r| {
        let (target, name) = (a.u(0), a.u(1));
        if name != 0 && c.p.framebuffer(name).is_none() {
            return c.x.mistake(c"binding of an unknown framebuffer");
        }
        c.c.with(|e| {
            if [gl::FRAMEBUFFER, gl::DRAW_FRAMEBUFFER].contains(&target) {
                e.state.draw_framebuffer = name;
            }
            if [gl::FRAMEBUFFER, gl::READ_FRAMEBUFFER].contains(&target) {
                e.state.read_framebuffer = name;
            }
        });
        Ok(())
    };
    /* what was in it may be lost: keeping it is one outcome */
    glInvalidateNamedFramebufferData = |c, _a, _r| {
        if c.watch() & PASSES != 0 {
            c.invalidated();
        }
        Ok(())
    };
    glBlitFramebuffer = |c, a, _r| c.blit([a.int(0), a.int(1), a.int(2), a.int(3)], [a.int(4), a.int(5), a.int(6), a.int(7)], a.u(8), a.u(9));
    /* clears */
    glClear = |c, a, _r| {
        let s = c.state(|s: &State| (s.clear_color.map(f32::to_bits), s.clear_depth, s.clear_stencil));
        let has = |bit| a.u(0) & bit != 0;
        let colors = has(gl::COLOR_BUFFER_BIT).then_some(Colors { only: None, value: s.0 });
        c.clear(colors, has(gl::DEPTH_BUFFER_BIT).then_some(s.1), has(gl::STENCIL_BUFFER_BIT).then_some(s.2))
    };
    glClearBufferfv = |c, a, _r| c.clear_floats(a.u(0), a.int(1), a.at(2));
    glClearBufferiv = |c, a, _r| {
        let value = a.at::<u32>(2);
        match a.u(0) {
            _ if value.is_null() => c.x.mistake(c"glClearBufferiv data"),
            gl::STENCIL => c.clear(None, None, Some(value.cast::<i32>().read_unaligned())),
            gl::COLOR => c.clear(Some(Colors::one(a.int(1), value)), None, None),
            _ => c.x.mistake(c"glClearBufferiv buffer"),
        }
    };
    glClearBufferuiv = |c, a, _r| {
        let value = a.at::<u32>(2);
        if value.is_null() || a.u(0) != gl::COLOR {
            return c.x.mistake(c"glClearBufferuiv");
        }
        c.clear(Some(Colors::one(a.int(1), value)), None, None)
    };
    glClearBufferfi = |c, a, _r| {
        if a.u(0) != gl::DEPTH_STENCIL {
            return c.x.mistake(c"glClearBufferfi buffer");
        }
        c.clear(None, Some(a.float(2)), Some(a.int(3)))
    };
    glClearNamedFramebufferfv = |c, a, _r| c.elsewhere(a.u(0), || c.clear_floats(a.u(1), a.int(2), a.at(3)));
    glClearNamedFramebufferfi = |c, a, _r| {
        if a.u(1) != gl::DEPTH_STENCIL {
            return c.x.mistake(c"glClearNamedFramebufferfi");
        }
        c.elsewhere(a.u(0), || c.clear(None, Some(a.float(3)), Some(a.int(4))))
    };
    /* barriers */
    glMemoryBarrier = |c, a, _r| c.memory_barrier(a.u(0));
    glTextureBarrierNV = |c, a, _r| {
        c.because(Some(c"texture-barrier"), 0);
        c.memory_barrier(a.u(0))
    };
    /* queries */
    glGenQueries = |c, a, _r| {
        c.c.new_names(a.int(0), a.at(1), c"glGenQueries arguments", |name| {
            c.p.queries.borrow_mut().insert(name, Query::default());
        })
    };
    glDeleteQueries = |c, a, _r| {
        for name in list(a.int(0), a.at(1)) {
            if c.renew(name) == Some(false) {
                return c.x.mistake(c"deleting an active query");
            }
            c.p.queries.borrow_mut().remove(&name);
        }
        Ok(())
    };
    glIsQuery = |c, a, r| {
        *r = c.p.query(a.u(0), |_| ()).is_some().into();
        Ok(())
    };
    glQueryCounter = |c, a, _r| c.time_now(a.u(0), a.u(1));
    glBeginQuery = |c, a, _r| c.begin_query(a.u(0), a.u(1));
    glEndQuery = |c, _a, _r| c.end_query();
    glGetQueryObjectiv | glGetQueryObjectuiv = |c, a, _r| c.answer(a.u(0), a.u(1), a.at(2), false);
    glGetQueryObjectui64v = |c, a, _r| c.answer(a.u(0), a.u(1), a.at(2), true);
    /* syncs */
    glFenceSync = |c, a, r| {
        if a.u(0) != gl::SYNC_GPU_COMMANDS_COMPLETE {
            return c.x.mistake(c"glFenceSync condition");
        }
        c.submit(c"fence")?;
        *r = c.p.next_sync.get();
        c.p.next_sync.set(*r + 1);
        c.p.syncs.borrow_mut().insert(*r, *c.x.v.submitted);
        Ok(())
    };
    glClientWaitSync = |c, a, r| {
        *r = c.wait_sync(a.i[0], a.i[2])?;
        Ok(())
    };
    glDeleteSync = |c, a, _r| {
        c.p.syncs.borrow_mut().remove(&a.i[0]);
        Ok(())
    };
    glFinish = |c, _a, _r| {
        c.submit(c"finish")?;
        c.x.gpu.wait_for(*c.x.v.submitted)
    };
}
