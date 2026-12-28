//! The game's draws and dispatches (`vk_gl_draw.cpp` is the C++ version): the pipeline, the state set in the command
//! buffer, the vertex and index buffers, by name or by GPU address. What a program reads is in `descriptors`.
//!
//! The temporal stage looks at the draws (`watch`). It may come back here (it asks for a buffer by its address), so
//! nothing stays borrowed across that.
use super::{
    buffers::GuestBuffer,
    descriptors::{Blocks, Frames, Room, Sets},
    gpu::call,
    images::{Done, Executor, View},
    objects::{self, Map},
    passes::Passes,
    programs::{self, Blend, Description, ProgramState, Work, base},
    ring::Ring,
    state::{self, ATTRIBUTES, Attribute, COLORS, Handler, State, commands, element},
    watch::{COUNTS, DRAWS, MODE, TEXT, TIMES},
};
use crate::{
    Status,
    graphics::{self, BUFFER, stream::Args},
    shaders,
};
use ash::vk::{self, Format as F, Handle};
use std::{
    cell::{Cell, RefCell},
    ffi::CStr,
    ptr,
};

pub const SETS: usize = 4;
/// The vertex binding of the attributes without an array.
const DEFAULTS: u32 = 15;

/* ---- what is shared with C++ (vk_gl.h) */
/// What the pass draws to.
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
struct Target {
    count: u32,
    colors: [vk::Format; COLORS],
    depth: vk::Format,
    stencil: vk::Format,
}
/// `DrawState`.
#[repr(C)]
pub struct Shared {
    draws: Option<Box<Draws>>,
    pub(super) cmd: vk::CommandBuffer,
    pipeline: vk::Pipeline,
    pub(super) layout: vk::PipelineLayout,
    pub(super) sets: [vk::DescriptorSet; SETS],
    pub(super) frame_draws: u64,
    pub(super) descriptor_sets: u64,
    pub(super) uniform_uploads: u64,
    pub(super) uniform_bytes: u64,
    pub(super) misaligned: u64,
    negative_depth: u64,
    /// Draws whose pipeline the driver refused.
    skipped: u64,
    width: u32,
    height: u32,
    layers: u32,
    target: Target,
    pub(super) rendering: bool,
    /// The draw failed by the game's mistake.
    pub(super) mistaken: bool,
}
/// The open pass, for a clear.
pub struct Pass {
    pub cmd: vk::CommandBuffer,
    pub size: [u32; 2],
    pub layers: u32,
    pub count: u32,
    pub colors: [vk::Format; COLORS],
    pub depth: vk::Format,
    pub stencil: vk::Format,
}
impl Shared {
    /// This is the open command buffer; whether it is a new one, which has nothing bound.
    pub fn fresh(&mut self, cmd: vk::CommandBuffer) -> bool {
        let new = self.cmd != cmd;
        if new {
            (self.cmd, self.rendering) = (cmd, false);
            (self.pipeline, self.layout, self.sets) = Default::default();
        }
        new
    }
    /// Something else was bound since: the next draw binds all of its own.
    pub fn unbound(&mut self) {
        (self.pipeline, self.layout, self.sets) = Default::default();
    }
    /// A pass began.
    pub fn on(&mut self, [width, height]: [u32; 2], layers: u32, count: u32, colors: [vk::Format; COLORS], depth: vk::Format, stencil: vk::Format) {
        (self.rendering, self.width, self.height, self.layers) = (true, width, height, layers);
        self.target = Target { count, colors, depth, stencil };
    }
    pub fn pass(&self) -> Pass {
        let Target { count, colors, depth, stencil } = self.target;
        Pass { cmd: self.cmd, size: [self.width, self.height], layers: self.layers, count, colors, depth, stencil }
    }
}
const _: () = assert!(size_of::<Shared>() == 184 && std::mem::offset_of!(Shared, target) == 132);
/// `BufRef`: `size` bytes of a buffer, from `offset` on.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Bytes {
    pub buffer: vk::Buffer,
    pub offset: u64,
    pub size: u64,
    pub of: *mut GuestBuffer,
}
/// One draw of the GPU's.
#[derive(Default)]
pub struct Drawn {
    pub vertices: u64,
    /// The rest is told, too.
    pub geometry: bool,
    pub indexed: bool,
    pub instances: u32,
    pub index_buffer: u64,
    pub first: u64,
    pub count: u64,
    pub base_vertex: i64,
    pub vertex_hash: u64,
}
/* the modes of `FGO_VK_DIAG` */
const MODE_POINT: u32 = 1;
const MODE_CONSTANT: u32 = 2;
const MODE_DISCARD: u32 = 3;

/* ---- what the draws keep */
/// What decides a pipeline, but for the vertex arrays and the blending.
#[derive(Clone, Copy, PartialEq)]
struct Look {
    program: *const ProgramState,
    generation: u64,
    class: u32,
    flags: u32,
    target: Target,
}
/// A pipeline, and all it was made for.
#[derive(Clone, Copy)]
struct Prepared {
    look: Look,
    attributes: [Attribute; ATTRIBUTES],
    divisors: [u32; ATTRIBUTES],
    blend: [Blend; COLORS],
    pipeline: vk::Pipeline,
    /// The vertex bindings it reads, one bit each.
    bindings: u32,
}
/// What is kept of a program, from each link on. C++ reads `blocks`.
#[repr(C)]
#[derive(Default)]
pub struct Kept {
    pub(super) blocks: Blocks,
    pub(super) sets: Sets,
    /// The last ones, the newest first.
    pipelines: RefCell<Vec<Prepared>>,
}
const PIPELINES: usize = 4;
/// The state set in the command buffer, in groups: numbers, compared bit for bit.
#[derive(Clone, Copy, Default, PartialEq)]
struct Fixed {
    viewport: [u32; 6],
    scissor: [u32; 4],
    raster: Raster,
    depth: Depth,
    stencil: Stencil,
    constants: [u32; 4],
    colors: Colors,
}
#[derive(Clone, Copy, Default, PartialEq)]
struct Raster {
    cull: vk::CullModeFlags,
    front: vk::FrontFace,
    topology: vk::PrimitiveTopology,
    restart: bool,
    discard: bool,
    line: u32,
}
#[derive(Clone, Copy, Default, PartialEq)]
struct Depth {
    test: bool,
    write: bool,
    compare: vk::CompareOp,
    bounds_test: bool,
    bounds: [u32; 2],
}
#[derive(Clone, Copy, Default, PartialEq)]
struct Stencil {
    test: bool,
    /// Front, back.
    faces: [Face; 2],
}
#[derive(Clone, Copy, Default, PartialEq)]
struct Face {
    fail: vk::StencilOp,
    pass: vk::StencilOp,
    depth_fail: vk::StencilOp,
    compare: vk::CompareOp,
    read: u32,
    write: u32,
    reference: u32,
}
#[derive(Clone, Copy, Default, PartialEq)]
struct Colors {
    count: u32,
    on: [vk::Bool32; COLORS],
    /// As `VkColorBlendEquationEXT` has them.
    equations: [[i32; 6]; COLORS],
    masks: [u32; COLORS],
}
#[derive(Clone, Copy, Default, PartialEq)]
struct VertexBuffer {
    buffer: vk::Buffer,
    offset: u64,
    stride: u64,
}
/// A buffer the game has the address of. Null: none.
#[derive(Clone, Copy)]
struct Area {
    start: u64,
    of: *mut GuestBuffer,
}
pub struct Draws {
    pub(super) frames: Frames,
    pub(super) offsets: RefCell<[Vec<u32>; SETS]>,
    pub(super) room: Cell<Room>,
    /// The state last set, during the recording with this serial.
    fixed: RefCell<Fixed>,
    fixed_serial: Cell<u64>,
    /// The blending set is still what counts: a pipeline with its own replaces it.
    fixed_colors: Cell<bool>,
    /// The last buffers asked for by address: draws in a row have a few, at changing places.
    areas: [Cell<Area>; 8],
    next_area: Cell<usize>,
    areas_epoch: Cell<u64>,
    /// The last draw's.
    last: RefCell<Option<Prepared>>,
    vertex: [Cell<VertexBuffer>; ATTRIBUTES],
    vertex_serial: Cell<u64>,
    /// Those a vertex buffer can have, asked once.
    formats: RefCell<Map<i32, bool>>,
}
impl Default for Draws {
    fn default() -> Self {
        Self {
            frames: Frames::default(),
            offsets: RefCell::default(),
            room: Cell::default(),
            fixed: RefCell::default(),
            fixed_serial: Cell::new(0),
            fixed_colors: Cell::new(false),
            areas: [const { Cell::new(Area { start: 0, of: ptr::null_mut() }) }; 8],
            next_area: Cell::new(0),
            areas_epoch: Cell::new(0),
            last: RefCell::default(),
            vertex: Default::default(),
            vertex_serial: Cell::new(0),
            formats: RefCell::default(),
        }
    }
}
impl Draws {
    /// # Safety
    /// `DrawState` of an executor, without draws.
    pub unsafe fn open(e: *mut Shared) {
        // SAFETY: the caller's.
        unsafe { (*e).draws = Some(Box::default()) }
    }
    /// # Safety
    /// The view of an executor, on its thread; the GPU is idle and every program is forgotten.
    pub unsafe fn close(v: &View) {
        // SAFETY: the caller's.
        if let Some(draws) = unsafe { (*v.drawing).draws.take() } {
            // SAFETY: as above.
            draws.frames.close(&unsafe { Executor::new(v) }.gpu);
        }
    }
    /// # Safety
    /// The view of a live executor, on its thread, between `open` and `close`.
    unsafe fn of(v: &View) -> &Self {
        // SAFETY: the caller's; the box is in place, and only `close` takes it out.
        unsafe { (*v.drawing).draws.as_deref().expect("no draws") }
    }
    /// # Safety
    /// As `of`: a frame was presented.
    pub unsafe fn turn(v: &View) -> Done {
        // SAFETY: the caller's.
        unsafe { Self::of(v).frames.turn(&Executor::new(v).gpu, *v.submitted) }
    }
    /// The program is linked `again`, or gone: nothing kept of it is good.
    ///
    /// # Safety
    /// As `of`, with a program that lives.
    pub unsafe fn forget(v: &View, p: *mut ProgramState, again: bool) {
        // SAFETY: the caller's; `draws` is a box of here, or null.
        unsafe {
            Self::of(v).last.take();
            let old = std::mem::replace(&mut (*p).draws, if again { Box::into_raw(Box::<Kept>::default()) } else { ptr::null_mut() });
            if !old.is_null() {
                drop(Box::from_raw(old));
            }
        }
    }
}

/* ---- OpenGL's names in Vulkan */
mod gl {
    pub use super::super::images::gl::*;
    pub const FRONT: u32 = 0x0404;
    pub const FRONT_AND_BACK: u32 = 0x0408;
    pub const CW: u32 = 0x0900;
    pub const NEGATIVE_ONE_TO_ONE: u32 = 0x935E;
    pub const INT_2_10_10_10_REV: u32 = 0x8D9F;
}
fn topology(mode: u32) -> Option<vk::PrimitiveTopology> {
    use vk::PrimitiveTopology as T;
    Some(match mode {
        0 => T::POINT_LIST,
        1 => T::LINE_LIST,
        3 => T::LINE_STRIP,
        4 => T::TRIANGLE_LIST,
        5 => T::TRIANGLE_STRIP,
        6 => T::TRIANGLE_FAN,
        0xA => T::LINE_LIST_WITH_ADJACENCY,
        0xB => T::LINE_STRIP_WITH_ADJACENCY,
        0xC => T::TRIANGLE_LIST_WITH_ADJACENCY,
        0xD => T::TRIANGLE_STRIP_WITH_ADJACENCY,
        0xE => T::PATCH_LIST,
        _ => return None,
    })
}
/// Pipelines are the same within one.
fn class(t: vk::PrimitiveTopology) -> u32 {
    use vk::PrimitiveTopology as T;
    match t {
        T::POINT_LIST => 0,
        T::LINE_LIST | T::LINE_STRIP | T::LINE_LIST_WITH_ADJACENCY | T::LINE_STRIP_WITH_ADJACENCY => 1,
        T::PATCH_LIST => 3,
        _ => 2,
    }
}
fn is_strip(t: vk::PrimitiveTopology) -> bool {
    use vk::PrimitiveTopology as T;
    matches!(t, T::TRIANGLE_STRIP | T::LINE_STRIP | T::TRIANGLE_FAN | T::LINE_STRIP_WITH_ADJACENCY | T::TRIANGLE_STRIP_WITH_ADJACENCY)
}
fn compare(f: u32) -> vk::CompareOp {
    let op = f.wrapping_sub(gl::NEVER);
    if op < 8 { vk::CompareOp::from_raw(op as i32) } else { vk::CompareOp::ALWAYS }
}
fn stencil_op(o: u32) -> vk::StencilOp {
    use vk::StencilOp as S;
    match o {
        0 => S::ZERO,
        0x1E01 => S::REPLACE,
        0x1E02 => S::INCREMENT_AND_CLAMP,
        0x1E03 => S::DECREMENT_AND_CLAMP,
        0x150A => S::INVERT,
        0x8507 => S::INCREMENT_AND_WRAP,
        0x8508 => S::DECREMENT_AND_WRAP,
        _ => S::KEEP,
    }
}
/* Vulkan has the formats of one layout in a row: UNORM, SNORM, USCALED, SSCALED, UINT, SINT */
const BYTES: [F; 4] = [F::R8_UNORM, F::R8G8_UNORM, F::R8G8B8_UNORM, F::R8G8B8A8_UNORM];
const SHORTS: [F; 4] = [F::R16_UNORM, F::R16G16_UNORM, F::R16G16B16_UNORM, F::R16G16B16A16_UNORM];
const PACKED: F = F::A2B10G10R10_UNORM_PACK32;
const SCALED: i32 = 2;
const WHOLE: i32 = 4;
fn after(first: F, by: i32) -> F {
    F::from_raw(first.as_raw() + by)
}
fn vertex_format(a: &Attribute) -> Option<F> {
    let n = if (1..=4).contains(&a.size) { a.size as usize - 1 } else { 3 };
    let read = match (a.integer, a.normalized) {
        (true, _) => WHOLE,
        (_, true) => 0,
        _ => SCALED,
    };
    let packed = if a.normalized { 0 } else { SCALED };
    Some(match a.kind {
        gl::FLOAT => [F::R32_SFLOAT, F::R32G32_SFLOAT, F::R32G32B32_SFLOAT, F::R32G32B32A32_SFLOAT][n],
        gl::HALF_FLOAT => [F::R16_SFLOAT, F::R16G16_SFLOAT, F::R16G16B16_SFLOAT, F::R16G16B16A16_SFLOAT][n],
        gl::UNSIGNED_BYTE => after(BYTES[n], read),
        gl::BYTE => after(BYTES[n], read + 1),
        gl::UNSIGNED_SHORT => after(SHORTS[n], read),
        gl::SHORT => after(SHORTS[n], read + 1),
        gl::UNSIGNED_INT if a.integer => [F::R32_UINT, F::R32G32_UINT, F::R32G32B32_UINT, F::R32G32B32A32_UINT][n],
        gl::INT if a.integer => [F::R32_SINT, F::R32G32_SINT, F::R32G32B32_SINT, F::R32G32B32A32_SINT][n],
        gl::UNSIGNED_INT_2_10_10_10_REV => after(PACKED, packed),
        gl::INT_2_10_10_10_REV => after(PACKED, packed + 1),
        gl::UNSIGNED_INT_10F_11F_11F_REV => F::B10G11R11_UFLOAT_PACK32,
        _ => return None,
    })
}
/// The same bytes as whole numbers, for a format that reads whole numbers as floats; and whether they have a sign.
fn as_whole(f: F) -> Option<(F, bool)> {
    let mut firsts = BYTES.iter().chain(&SHORTS).chain([&PACKED]);
    let signed = firsts.find_map(|first| match f.as_raw() - first.as_raw() {
        SCALED => Some(false),
        3 => Some(true),
        _ => None,
    })?;
    Some((after(f, WHOLE - SCALED), signed))
}
/// What an attribute without an array reads, and where in the defaults: 0, 0, 0, 1 of its kind.
fn default_value(kind: u32) -> (F, u32) {
    match kind {
        base::INT => (F::R32G32B32A32_SINT, 16),
        base::UINT => (F::R32G32B32A32_UINT, 32),
        _ => (F::R32G32B32A32_SFLOAT, 0),
    }
}
fn bits(mut mask: u32) -> impl Iterator<Item = u32> {
    std::iter::from_fn(move || {
        let lowest = (mask != 0).then(|| mask.trailing_zeros())?;
        mask &= mask - 1;
        Some(lowest)
    })
}
fn hashed(h: u64, (buffer, offset): (vk::Buffer, u64), binding: u32) -> u64 {
    [buffer.as_raw(), offset, binding.into()].iter().fold(h, |h, v| (h ^ v).wrapping_mul(0x100_0000_01b3))
}
const HASH: u64 = 0x8422_2325_cbf2_9ce4;

/// `FGO_VK_CALL_TIMING`: the time of a draw's stages, in the processor's ticks.
struct Clock {
    to: *mut [u64; 6],
    since: u64,
}
pub fn ticks() -> u64 {
    #[cfg(target_arch = "x86_64")]
    // SAFETY: every such processor has it.
    return unsafe { std::arch::x86_64::_rdtsc() };
    #[cfg(not(target_arch = "x86_64"))]
    0
}
impl Clock {
    fn stage(&mut self, n: usize) {
        if !self.to.is_null() {
            let now = ticks();
            // SAFETY: the renderer's numbers, on its thread.
            unsafe { (*self.to)[n] += now.wrapping_sub(self.since) }
            self.since = now;
        }
    }
}

/// The executor, for one draw.
pub struct Calls<'a> {
    pub(super) c: state::Calls<'a>,
    pub(super) x: Executor<'a>,
    pub(super) d: &'a Draws,
    pub(super) p: &'a Passes,
}
/// A draw that can be recorded.
struct Setup {
    program: *mut ProgramState,
    bindings: u32,
}
/// The draws of a bindless command name their buffers so.
#[repr(C)]
#[derive(Clone, Copy)]
struct Named {
    index: u32,
    reserved: u32,
    address: u64,
    length: u64,
}
const NAMED: usize = size_of::<Named>();
#[derive(Clone, Copy)]
struct Indices {
    kind: vk::IndexType,
    bytes: u64,
}

impl<'a> Calls<'a> {
    /// # Safety
    /// A live executor, on its thread.
    pub unsafe fn new(e: *mut state::Shared) -> Self {
        // SAFETY: the caller's.
        unsafe {
            let c = state::Calls::new(e);
            Self { x: Executor::new(c.v), d: Draws::of(c.v), p: Passes::of(c.v), c }
        }
    }
    /* one change, or a copy of what is wanted: `f` calls nothing that comes back here */
    pub(super) fn drawing<T>(&self, f: impl FnOnce(&mut Shared) -> T) -> T {
        // SAFETY: `new`'s, on one thread; the draws are in a box of their own.
        f(unsafe { &mut *self.x.v.drawing })
    }
    pub(super) fn state<T>(&self, f: impl FnOnce(&State) -> T) -> T {
        self.c.with(|e| f(&e.state))
    }
    pub(super) fn objects<T>(&self, f: impl FnOnce(&objects::Shared) -> T) -> T {
        // SAFETY: as above.
        f(unsafe { &*self.x.v.shared })
    }
    pub(super) fn ring<T>(&self, f: impl FnOnce(&mut Ring) -> T) -> T {
        // SAFETY: the device's, on its thread.
        f(unsafe { &mut *self.x.v.ring })
    }
    /// # Safety
    /// A program that lives and is linked.
    pub(super) unsafe fn kept(&self, p: *mut ProgramState) -> &'a Kept {
        // SAFETY: the caller's: `forget` put it there when it was linked.
        unsafe { &*(*p).draws }
    }
    pub(super) fn refuse<T>(&self, reason: &CStr, text: &str) -> Done<T> {
        self.x.note(reason, text);
        Err(Status::Unavailable)
    }

    /* ---- for the diagnostics */
    /// One draw of the GPU's.
    fn tell(&self, what: impl FnOnce() -> Drawn) {
        if self.watch() & COUNTS != 0 {
            self.drew(&what());
        }
    }
    /// One draw of the game's.
    fn count(&self) -> Done {
        self.x.stats(|s| s.draws += 1);
        self.drawing(|d| d.frame_draws += 1);
        if self.watch() & COUNTS != 0 {
            self.drawn();
        }
        Ok(())
    }
    fn clock(&self) -> Clock {
        let on = self.watch() & TIMES != 0;
        Clock { to: if on { self.x.v.stage_ticks } else { ptr::null_mut() }, since: if on { ticks() } else { 0 } }
    }

    /* ---- buffers */
    pub(super) fn buffer(&self, name: u32) -> Option<&'a mut GuestBuffer> {
        // SAFETY: the device's, on its thread; a buffer's own place, and no two of these are used at once.
        unsafe { graphics::ffi::fgo_device_payload(self.x.v.device, name, BUFFER).cast::<GuestBuffer>().as_mut() }
    }
    /// None for name 0, for a buffer that is not there, and past its end.
    pub fn by_name(&self, name: u32, offset: u64) -> Option<Bytes> {
        let b = if name != 0 { self.buffer(name) } else { None }.filter(|b| offset <= b.bytes)?;
        Some(Bytes { buffer: b.reached(), offset, size: b.bytes - offset, of: b })
    }
    /// The buffer that has a GPU address (NV_shader_buffer_load).
    pub fn by_address(&self, address: u64, length: u64) -> Option<Bytes> {
        if address == 0 {
            return None;
        }
        let length = length.max(1);
        // SAFETY: the device's, on its thread.
        let epoch = unsafe { *self.x.v.buffer_epoch };
        if self.d.areas_epoch.replace(epoch) != epoch {
            self.d.areas.iter().for_each(|a| a.set(Area { start: 0, of: ptr::null_mut() }));
        }
        let known = self.d.areas.iter().map(Cell::get).filter(|a| !a.of.is_null()).find_map(|a| {
            // SAFETY: no buffer was released since it was put there.
            let b = unsafe { &*a.of };
            let offset = address.checked_sub(a.start).filter(|&at| b.holds(at, length) && at < b.bytes)?;
            Some(Bytes { buffer: b.handle, offset, size: b.bytes - offset, of: a.of })
        });
        if known.is_some() {
            return known;
        }
        let mut found = graphics::View::default();
        // SAFETY: the device, on its thread.
        if unsafe { graphics::ffi::fgo_address_resolve(self.x.v.device, address, length, &mut found) } != 0 {
            return None;
        }
        let b = self.by_name(found.resource, found.offset)?;
        if let Some(start) = address.checked_sub(found.offset) {
            let next = self.d.next_area.get();
            self.d.next_area.set((next + 1) % self.d.areas.len());
            self.d.areas[next].set(Area { start, of: b.of });
        }
        Some(b)
    }
    /// What is bound to a vertex binding, and its stride.
    fn vertex_buffer(&self, binding: u32) -> Option<VertexBuffer> {
        if binding == DEFAULTS {
            return Some(VertexBuffer { buffer: self.objects(|o| o.defaults), offset: 0, stride: 0 });
        }
        let (b, by_address) = self.state(|s| (s.bindings[binding as usize], s.attributes_by_address));
        let found = if by_address { self.by_address(b.address, b.length) } else { self.by_name(b.buffer, b.offset) }?;
        Some(VertexBuffer { buffer: found.buffer, offset: found.offset, stride: b.stride.into() })
    }
    fn bind_vertex_buffer(&self, binding: u32, b: &VertexBuffer) {
        let (gpu, cmd) = (&self.x.gpu, self.drawing(|d| d.cmd));
        call!(gpu.CmdBindVertexBuffers2(cmd, binding, 1, &b.buffer, &b.offset, ptr::null(), &b.stride));
    }
    fn bind_vertex_buffers(&self, bindings: u32) -> Option<()> {
        /* not again within a recording; the bindless draws bind their own and clear this */
        let recording = self.x.gpu.recording_serial();
        if bindings != 0 && self.d.vertex_serial.replace(recording) != recording {
            self.d.vertex.iter().for_each(|v| v.set(VertexBuffer::default()));
        }
        for n in bits(bindings) {
            let Some(b) = self.vertex_buffer(n) else {
                let by_address = u32::from(self.state(|s| s.attributes_by_address));
                self.x.note(c"vbuf", &format!("vertex binding {n} has no buffer (unified {by_address})"));
                return None;
            };
            if self.d.vertex[n as usize].replace(b) != b {
                self.bind_vertex_buffer(n, &b);
            }
        }
        Some(())
    }
    fn vertex_hash(&self, bindings: u32) -> u64 {
        bits(bindings).fold(HASH, |h, n| {
            let b = self.d.vertex[n as usize].get();
            hashed(h, (b.buffer, b.offset), n)
        })
    }
    fn indices(&self, kind: u32) -> Done<Indices> {
        match kind {
            gl::UNSIGNED_SHORT => Ok(Indices { kind: vk::IndexType::UINT16, bytes: 2 }),
            gl::UNSIGNED_INT => Ok(Indices { kind: vk::IndexType::UINT32, bytes: 4 }),
            gl::UNSIGNED_BYTE if self.x.v.can & programs::BYTE_INDICES != 0 => Ok(Indices { kind: vk::IndexType::UINT8_EXT, bytes: 1 }),
            gl::UNSIGNED_BYTE => self.refuse(c"index8", "8-bit indices without VK_EXT_index_type_uint8"),
            _ => self.refuse(c"itype", &format!("index type 0x{kind:x}")),
        }
    }
    fn index_buffer(&self) -> Done<Bytes> {
        let (name, by_address, range) = self.state(|s| (s.element_buffer, s.elements_by_address, s.elements));
        let found = if by_address { self.by_address(range.address, range.length) } else { self.by_name(name, 0) };
        found.map_or_else(|| self.refuse(c"ibuf", "indexed draw without an element buffer"), Ok)
    }

    /* ---- the pipeline */
    fn supported(&self, format: F) -> bool {
        if let Some(known) = self.d.formats.borrow().get(&format.as_raw()) {
            return *known;
        }
        let (gpu, mut properties) = (&self.x.gpu, vk::FormatProperties::default());
        call!(gpu.GetPhysicalDeviceFormatProperties(self.x.v.physical, format, &mut properties));
        /* FGO_VK_DISABLE=scaled: whole numbers read as floats are missing, as on some GPUs of phones */
        let missing = || as_whole(format).is_some() && shaders::option("FGO_VK_DISABLE").is_some_and(|v| v.contains("scaled"));
        let supported = properties.buffer_features.contains(vk::FormatFeatureFlags::VERTEX_BUFFER) && !missing();
        self.d.formats.borrow_mut().insert(format.as_raw(), supported);
        let said = if supported { "supported" } else { "NOT supported" };
        gpu.log(u32::from(!supported), &format!("vulkan executor: vertex format {} {said}", format.as_raw()));
        supported
    }
    /// The vertex attributes of the program: those with an array, and the defaults. `whole` gets the inputs that are read as
    /// whole numbers, without and with a sign, for the vertex stage to make floats of. None: refused.
    fn attributes(
        &self,
        p: &ProgramState,
        arrays: &[Attribute; ATTRIBUTES],
        out: &mut [vk::VertexInputAttributeDescription; ATTRIBUTES],
        whole: &mut [u32; 2],
    ) -> Option<usize> {
        let mut count = 0;
        for at in bits(p.vertex_inputs & 0xFFFF) {
            let (a, wants) = (&arrays[at as usize], p.input_base[at as usize]);
            out[count] = if a.enabled {
                let Some(mut format) = vertex_format(a) else {
                    self.x.note(c"vformat", &format!("vertex attribute type 0x{:x} size {} has no Vulkan format", a.kind, a.size));
                    return None;
                };
                if !self.supported(format) {
                    let Some((other, signed)) = as_whole(format).filter(|w| wants == base::FLOAT && self.supported(w.0)) else {
                        let normalized = if a.normalized { " normalized" } else { "" };
                        let text = format!(
                            "vertex format {} (GL type 0x{:x} size {}{normalized}) is not a vertex buffer format on this device",
                            format.as_raw(),
                            a.kind,
                            a.size
                        );
                        self.x.note(c"vformat-support", &text);
                        return None;
                    };
                    format = other;
                    whole[usize::from(signed)] |= 1 << at;
                }
                vk::VertexInputAttributeDescription { location: at, binding: a.binding & 15, format, offset: a.relative }
            } else {
                let (format, offset) = default_value(wants);
                vk::VertexInputAttributeDescription { location: at, binding: DEFAULTS, format, offset }
            };
            count += 1;
        }
        /* an array in the shader is one variable: when an element is read as whole numbers, all of them are */
        for _ in 0..2 {
            for a in &mut out[..count] {
                let (at, all) = (a.location as usize, whole[0] | whole[1]);
                let (head, span) = (u32::from(p.input_head[at]), u32::from(p.input_span[at]));
                if span <= 1 || all >> at & 1 != 0 {
                    continue;
                }
                let Some(like) = bits(all).filter(|n| (head..head + span).contains(n)).last() else { continue };
                let signed = whole[1] >> like & 1 != 0;
                if a.binding == DEFAULTS {
                    (a.format, a.offset) = default_value(if signed { base::INT } else { base::UINT });
                } else {
                    let Some((format, _)) = as_whole(a.format).filter(|w| w.1 == signed && self.supported(w.0)) else {
                        let text = format!(
                            "vertex input array element at location {at} (format {}) cannot be fetched as integers with the rest of its array",
                            a.format.as_raw()
                        );
                        self.x.note(c"vformat-support", &text);
                        return None;
                    };
                    a.format = format;
                }
                whole[usize::from(signed)] |= 1 << at;
            }
        }
        Some(count)
    }
    /// The program's pipeline for all this, made if there is none.
    fn new_pipeline(&self, p: *mut ProgramState, topology: vk::PrimitiveTopology, look: &Look, blend: &[Blend; COLORS], clock: &mut Clock) -> Option<Prepared> {
        let (attributes, divisors) = self.state(|s| (s.attributes, s.bindings.map(|b| b.divisor)));
        let mut described = [vk::VertexInputAttributeDescription::default(); ATTRIBUTES];
        let mut whole = [0; 2];
        // SAFETY: a linked program, which lives; borrowed for this only.
        let count = self.attributes(unsafe { &*p }, &attributes, &mut described, &mut whole)?;
        let described = &described[..count];
        let used = described.iter().fold(0u32, |all, a| all | 1 << a.binding);
        let mut bindings = [vk::VertexInputBindingDescription::default(); ATTRIBUTES];
        let binding_count = used.count_ones() as usize;
        for (b, n) in bindings.iter_mut().zip(bits(used)) {
            let by_instance = n != DEFAULTS && divisors[n as usize] != 0;
            let input_rate = if by_instance { vk::VertexInputRate::INSTANCE } else { vk::VertexInputRate::VERTEX };
            *b = vk::VertexInputBindingDescription { binding: n, stride: 0, input_rate };
        }
        let t = &look.target;
        let mut key = Vec::with_capacity(160);
        key.extend([look.generation as u32, (look.generation >> 32) as u32, look.class, look.flags, count as u32, used]);
        key.extend(described.iter().flat_map(|a| [a.location, a.binding, a.format.as_raw() as u32, a.offset]));
        key.extend(bindings[..binding_count].iter().map(|b| b.input_rate.as_raw() as u32));
        key.push(t.count);
        key.extend(t.colors[..t.count as usize].iter().chain([&t.depth, &t.stencil]).map(|f| f.as_raw() as u32));
        if !self.dynamic_blend() {
            for b in &blend[..t.count as usize] {
                let state = [b.source, b.target, b.source_alpha, b.target_alpha, b.equation, b.equation_alpha];
                key.push(u32::from(b.enable) | u32::from(b.mask) << 8);
                key.extend(state);
            }
        }
        let (alpha_to_coverage, depth_clamp, polygon) = self.state(|s| (s.alpha_to_coverage, s.depth_clamp, s.polygon_mode));
        let description = Description {
            key: key.as_ptr().cast(),
            key_bytes: size_of_val(&key[..]) as u64,
            bindings: bindings.as_ptr(),
            attributes: described.as_ptr(),
            binding_count: binding_count as u32,
            attribute_count: count as u32,
            topology,
            patch_points: 3,
            color_count: t.count,
            colors: t.colors,
            depth: t.depth,
            stencil: t.stencil,
            blend: *blend,
            polygon,
            clip_mask: look.flags >> CLIP_SHIFT & 0xFF,
            unsigned: whole[0],
            signed: whole[1],
            alpha_to_coverage,
            depth_clamp,
            constant: look.flags & CONSTANT != 0,
            zero: 0,
        };
        clock.stage(0);
        // SAFETY: a linked program of this executor; the lists live until the end of this.
        let pipeline = unsafe { self.work().pipeline(p, &description) };
        if pipeline == vk::Pipeline::null() {
            return None;
        }
        clock.stage(1);
        Some(Prepared { look: *look, attributes, divisors, blend: *blend, pipeline, bindings: used })
    }
    fn work(&self) -> Work<'a> {
        self.c.work()
    }
    /// The blending is set in the command buffer, not part of the pipelines.
    fn dynamic_blend(&self) -> bool {
        self.x.v.can & programs::DYNAMIC_BLEND != 0
    }
    /// The pipeline of the draw: the last one, one of the program's last ones, or a new one.
    fn pipeline(
        &self,
        p: *mut ProgramState,
        topology: vk::PrimitiveTopology,
        look: &Look,
        blend: &[Blend; COLORS],
        clock: &mut Clock,
    ) -> Option<(vk::Pipeline, u32)> {
        let same = |made: &&Prepared| {
            let colors = look.target.count as usize;
            made.look == *look
                && (self.dynamic_blend() || made.blend[..colors] == blend[..colors])
                && self.state(|s| made.attributes == s.attributes && made.divisors.iter().zip(&s.bindings).all(|(d, b)| *d == b.divisor))
        };
        let answer = |made: &Prepared| (made.pipeline, made.bindings);
        if let Some(found) = self.d.last.borrow().as_ref().filter(same).map(answer) {
            clock.stage(0);
            clock.stage(1);
            return Some(found);
        }
        // SAFETY: a linked program.
        let kept = unsafe { self.kept(p) };
        let known = kept.pipelines.borrow().iter().find(same).copied();
        let made = if let Some(known) = known {
            clock.stage(0);
            clock.stage(1);
            known
        } else {
            let made = self.new_pipeline(p, topology, look, blend, clock)?;
            let mut all = kept.pipelines.borrow_mut();
            all.truncate(PIPELINES - 1);
            all.insert(0, made);
            made
        };
        *self.d.last.borrow_mut() = Some(made);
        Some(answer(&made))
    }

    /* ---- the state set in the command buffer */
    fn fixed(&self, topology: vk::PrimitiveTopology, target: &Target, blend: &[Blend; COLORS], mode: u32) -> Fixed {
        let (width, height) = self.drawing(|d| (d.width, d.height));
        let (has_depth, has_stencil) = (target.depth != F::UNDEFINED, target.stencil != F::UNDEFINED);
        let wide = self.x.v.can & programs::WIDE_LINES != 0;
        let mut n = self.state(|s| {
            let [x, y, w, h] = s.viewport.map(|v| v as f32);
            let size = |v: f32| if v <= 0.0 { 1.0 } else { v };
            let mut scissor = [0, 0, width, height];
            if s.scissor_test {
                let [x, y, w, h] = s.scissor;
                let (left, top) = (x.max(0), y.max(0));
                let (right, bottom) = ((width as i32).min(x.wrapping_add(w)), (height as i32).min(y.wrapping_add(h)));
                scissor = [left, top, right.wrapping_sub(left).max(0), bottom.wrapping_sub(top).max(0)].map(|v| v as u32);
            }
            Fixed {
                viewport: [x, y, size(w), size(h), s.depth_range[0], s.depth_range[1]].map(f32::to_bits),
                scissor,
                raster: Raster {
                    cull: match s.cull_mode {
                        _ if !s.cull => vk::CullModeFlags::NONE,
                        gl::FRONT => vk::CullModeFlags::FRONT,
                        gl::FRONT_AND_BACK => vk::CullModeFlags::FRONT_AND_BACK,
                        _ => vk::CullModeFlags::BACK,
                    },
                    /* Vulkan's y axis points down, and images keep the game's order of rows: what turns left for OpenGL
                    turns right here. This also keeps gl_FrontFacing and the two stencil states on the sides the game means. */
                    front: if s.front_face == gl::CW { vk::FrontFace::COUNTER_CLOCKWISE } else { vk::FrontFace::CLOCKWISE },
                    topology,
                    restart: (s.restart_fixed || s.restart) && is_strip(topology),
                    discard: s.discard,
                    line: if wide { s.line_width } else { 1.0 }.to_bits(),
                },
                depth: Depth {
                    test: s.depth_test && has_depth,
                    write: s.depth_test && s.depth_write && has_depth,
                    compare: compare(s.depth_compare),
                    bounds_test: s.depth_bounds_test && has_depth,
                    bounds: s.depth_bounds.map(f32::to_bits),
                },
                stencil: Stencil {
                    test: s.stencil_test && has_stencil,
                    faces: s.stencil.map(|f| Face {
                        fail: stencil_op(f.fail),
                        pass: stencil_op(f.pass),
                        depth_fail: stencil_op(f.depth_fail),
                        compare: compare(f.compare),
                        read: f.mask & 0xFF,
                        write: f.write & 0xFF,
                        reference: f.reference & 0xFF,
                    }),
                },
                constants: s.blend_color.map(f32::to_bits),
                colors: Colors::default(),
            }
        });
        if self.dynamic_blend() {
            n.colors.count = target.count;
            for (k, b) in blend[..target.count as usize].iter().enumerate() {
                let q = b.equation();
                n.colors.on[k] = b.enable.into();
                n.colors.masks[k] = b.mask.into();
                n.colors.equations[k] = [
                    q.src_color_blend_factor.as_raw(),
                    q.dst_color_blend_factor.as_raw(),
                    q.color_blend_op.as_raw(),
                    q.src_alpha_blend_factor.as_raw(),
                    q.dst_alpha_blend_factor.as_raw(),
                    q.alpha_blend_op.as_raw(),
                ];
            }
        }
        match mode {
            MODE_POINT => n.scissor = [0, 0, 1, 1],
            MODE_DISCARD => n.raster.discard = true,
            _ => {}
        }
        n
    }
    /// Sets the groups that are not what this recording last had.
    fn set_fixed(&self, cmd: vk::CommandBuffer, n: &Fixed) {
        let gpu = &self.x.gpu;
        let recording = gpu.recording_serial();
        let new = self.d.fixed_serial.replace(recording) != recording;
        if new {
            self.d.fixed_colors.set(false);
        }
        /* a pipeline without colours has its own blending, too */
        let colors = n.colors.count != 0;
        let mut last = self.d.fixed.borrow_mut();
        if !new && (!colors || self.d.fixed_colors.get()) && *last == *n {
            return;
        }
        if new || last.viewport != n.viewport {
            let [x, y, width, height, min_depth, max_depth] = n.viewport.map(f32::from_bits);
            call!(gpu.CmdSetViewport(cmd, 0, 1, &vk::Viewport { x, y, width, height, min_depth, max_depth }));
        }
        if new || last.scissor != n.scissor {
            let [x, y, width, height] = n.scissor;
            let area = vk::Rect2D { offset: vk::Offset2D { x: x as i32, y: y as i32 }, extent: vk::Extent2D { width, height } };
            call!(gpu.CmdSetScissor(cmd, 0, 1, &area));
        }
        if new || last.raster != n.raster {
            let r = &n.raster;
            call!(gpu.CmdSetCullMode(cmd, r.cull));
            call!(gpu.CmdSetFrontFace(cmd, r.front));
            call!(gpu.CmdSetPrimitiveTopology(cmd, r.topology));
            call!(gpu.CmdSetPrimitiveRestartEnable(cmd, r.restart.into()));
            call!(gpu.CmdSetRasterizerDiscardEnable(cmd, r.discard.into()));
            call!(gpu.CmdSetLineWidth(cmd, f32::from_bits(r.line)));
            call!(gpu.CmdSetDepthBiasEnable(cmd, vk::FALSE));
        }
        if new || last.depth != n.depth {
            let d = &n.depth;
            call!(gpu.CmdSetDepthTestEnable(cmd, d.test.into()));
            call!(gpu.CmdSetDepthWriteEnable(cmd, d.write.into()));
            call!(gpu.CmdSetDepthCompareOp(cmd, d.compare));
            if self.x.v.can & programs::DEPTH_BOUNDS != 0 {
                call!(gpu.CmdSetDepthBoundsTestEnable(cmd, d.bounds_test.into()));
                call!(gpu.CmdSetDepthBounds(cmd, f32::from_bits(d.bounds[0]), f32::from_bits(d.bounds[1])));
            }
        }
        if new || last.stencil != n.stencil {
            call!(gpu.CmdSetStencilTestEnable(cmd, n.stencil.test.into()));
            let faces = [vk::StencilFaceFlags::FRONT, vk::StencilFaceFlags::BACK].into_iter().zip(&n.stencil.faces);
            for (side, f) in faces.filter(|_| n.stencil.test) {
                call!(gpu.CmdSetStencilOp(cmd, side, f.fail, f.pass, f.depth_fail, f.compare));
                call!(gpu.CmdSetStencilCompareMask(cmd, side, f.read));
                call!(gpu.CmdSetStencilWriteMask(cmd, side, f.write));
                call!(gpu.CmdSetStencilReference(cmd, side, f.reference));
            }
        }
        if new || last.constants != n.constants {
            call!(gpu.CmdSetBlendConstants(cmd, &n.constants.map(f32::from_bits)));
        }
        if colors && (!self.d.fixed_colors.get() || last.colors != n.colors) {
            let c = &n.colors;
            let equations = c.equations.map(|[a, b, c, d, e, f]| vk::ColorBlendEquationEXT {
                src_color_blend_factor: vk::BlendFactor::from_raw(a),
                dst_color_blend_factor: vk::BlendFactor::from_raw(b),
                color_blend_op: vk::BlendOp::from_raw(c),
                src_alpha_blend_factor: vk::BlendFactor::from_raw(d),
                dst_alpha_blend_factor: vk::BlendFactor::from_raw(e),
                alpha_blend_op: vk::BlendOp::from_raw(f),
            });
            let masks = c.masks.map(vk::ColorComponentFlags::from_raw);
            call!(gpu.CmdSetColorBlendEnableEXT(cmd, 0, c.count, c.on.as_ptr()));
            call!(gpu.CmdSetColorBlendEquationEXT(cmd, 0, c.count, equations.as_ptr()));
            call!(gpu.CmdSetColorWriteMaskEXT(cmd, 0, c.count, masks.as_ptr()));
        }
        self.d.fixed_colors.set(colors);
        *last = *n;
    }

    /* ---- a draw */
    /// The pass, the pipeline, the state and what the program reads. None: `failure` says what that is.
    fn prepare_once(&self, mode: u32) -> Option<Setup> {
        let mut clock = self.clock();
        let program = self.c.current();
        self.drawing(|d| d.mistaken = false);
        self.work().forget_refusal();
        // SAFETY: a program that lives, or none; a copy of what is wanted.
        let seen = unsafe { program.as_ref() }.filter(|p| p.linked && !p.compute).map(|p| (p.generation, p.writes_clip, p.uses_draw_id));
        let Some((generation, writes_clip, uses_draw_id)) = seen else {
            _ = self.x.mistake::<()>(c"draw without a linked graphics program");
            self.drawing(|d| d.mistaken = true);
            return None;
        };
        let Some(topology) = topology(mode) else {
            self.x.note(c"mode", &format!("draw mode 0x{mode:x} has no Vulkan topology"));
            return None;
        };
        if !self.begin() {
            return None;
        }
        /* of this pass */
        let watch = self.watch();
        let (cmd, target) = self.drawing(|d| (d.cmd, d.target));
        let (mut blend, flags, negative) = self.state(|s| {
            let flags = u32::from(s.alpha_to_coverage) | u32::from(s.depth_clamp) << 1 | s.polygon_mode << 4;
            let clip = if writes_clip { s.clip_mask } else { 0xFF };
            (s.blend, flags | clip << CLIP_SHIFT, s.clip_depth == gl::NEGATIVE_ONE_TO_ONE)
        });
        if negative {
            self.drawing(|d| d.negative_depth += 1);
        }
        for (b, format) in blend.iter_mut().zip(target.colors) {
            b.enable &= format != F::UNDEFINED;
        }
        let flags = flags | if watch >> MODE == MODE_CONSTANT { CONSTANT } else { 0 };
        let look = Look { program, generation, class: class(topology), flags, target };
        let (pipeline, bindings) = self.pipeline(program, topology, &look, &blend, &mut clock)?;
        let gpu = &self.x.gpu;
        if self.drawing(|d| std::mem::replace(&mut d.pipeline, pipeline)) != pipeline {
            call!(gpu.CmdBindPipeline(cmd, vk::PipelineBindPoint::GRAPHICS, pipeline));
            /* one without vertex buffers has their strides fixed, which forgets those that are set */
            if bindings == 0 {
                self.d.vertex_serial.set(0);
            }
        }
        self.set_fixed(cmd, &self.fixed(topology, &target, &blend, watch >> MODE));
        clock.stage(2);
        self.bind_descriptors(program, vk::PipelineBindPoint::GRAPHICS).ok()?;
        clock.stage(3);
        if uses_draw_id {
            self.push_draw_id(program, 0);
        }
        if watch & DRAWS != 0 {
            self.drawn_with(program);
        }
        Some(Setup { program, bindings })
    }
    /// A step can end the pass (a staged write, a texture's first layout). In the same command buffer everything bound stays,
    /// and beginning the pass again is enough; in another one all of it is done again.
    fn prepare(&self, mode: u32) -> Option<Setup> {
        for _ in 0..2 {
            let setup = self.prepare_once(mode)?;
            let (cmd, rendering) = self.drawing(|d| (d.cmd, d.rendering));
            let same = self.x.gpu.cmd().ok() == Some(cmd);
            if rendering && same {
                return Some(setup);
            }
            let which = if same { "same command buffer" } else { "new command buffer" };
            self.x.note(c"rendering-restarted", &format!("the rendering ended while a draw was prepared ({which})"));
            if same {
                return self.begin().then_some(setup);
            }
        }
        None
    }
    fn prepare_arrays(&self, mode: u32) -> Option<Setup> {
        self.prepare(mode).filter(|s| self.bind_vertex_buffers(s.bindings).is_some())
    }
    /// What a draw that cannot be is: nothing, after the game's mistake or when the driver refused its pipeline, or a stop.
    pub fn failure(&self) -> Done {
        if self.work().refused() {
            let skipped = self.drawing(|d| {
                d.skipped += 1;
                d.skipped
            });
            if (skipped - 1) & if skipped < 64 { 7 } else { 1023 } == 0 {
                self.x.note(c"pipeline-skip", &format!("{skipped} draw(s) skipped so far: their pipeline was refused by the driver"));
            }
            return Ok(());
        }
        if self.drawing(|d| d.mistaken) { Ok(()) } else { Err(Status::Unavailable) }
    }
    /// `gl_DrawIDARB`, for a program that reads it.
    fn push_draw_id(&self, program: *mut ProgramState, id: i32) {
        // SAFETY: a linked program, which lives; a copy.
        let (wanted, layout, stages) = unsafe { ((*program).uses_draw_id, (*program).layout, (*program).push_stages) };
        if wanted {
            self.x.gpu.push_constants(self.drawing(|d| d.cmd), layout, stages, &[id as u32, 0, 0, 0]);
        }
    }
    fn draw(&self, count: u32, instances: u32, first: u32, base_instance: u32) {
        let (gpu, cmd) = (&self.x.gpu, self.drawing(|d| d.cmd));
        call!(gpu.CmdDraw(cmd, count, instances, first, base_instance));
    }
    fn draw_indexed(&self, count: u32, instances: u32, first: u32, base_vertex: i32, base_instance: u32) {
        let (gpu, cmd) = (&self.x.gpu, self.drawing(|d| d.cmd));
        call!(gpu.CmdDrawIndexed(cmd, count, instances, first, base_vertex, base_instance));
    }
    fn bind_indices(&self, buffer: vk::Buffer, offset: u64, i: Indices) {
        let (gpu, cmd) = (&self.x.gpu, self.drawing(|d| d.cmd));
        call!(gpu.CmdBindIndexBuffer(cmd, buffer, offset, i.kind));
    }

    pub fn arrays(&self, mode: u32, first: i32, count: u32, instances: u32) -> Done {
        let Some(setup) = self.prepare_arrays(mode) else { return self.failure() };
        self.draw(count, instances, first as u32, 0);
        self.tell(|| Drawn {
            vertices: u64::from(count) * u64::from(instances),
            geometry: true,
            instances,
            first: i64::from(first) as u64,
            count: count.into(),
            vertex_hash: self.vertex_hash(setup.bindings),
            ..Drawn::default()
        });
        self.count()
    }
    fn elements(&self, mode: u32, count: u32, kind: u32, offset: u64, instances: u32, base_vertex: i32) -> Done {
        if count == 0 || instances == 0 {
            return Ok(());
        }
        let Some(setup) = self.prepare(mode) else { return self.failure() };
        let mut clock = self.clock();
        if self.bind_vertex_buffers(setup.bindings).is_none() {
            return self.failure();
        }
        clock.stage(4);
        let indices = self.indices(kind)?;
        let b = self.index_buffer()?;
        clock.stage(5);
        let at = b.offset.wrapping_add(offset);
        if !at.is_multiple_of(indices.bytes) {
            return self.refuse(c"ialign", "misaligned index offset");
        }
        self.bind_indices(b.buffer, at, indices);
        self.draw_indexed(count, instances, 0, base_vertex, 0);
        self.tell(|| Drawn {
            vertices: u64::from(count) * u64::from(instances),
            geometry: true,
            indexed: true,
            instances,
            index_buffer: b.buffer.as_raw(),
            first: at,
            count: count.into(),
            base_vertex: base_vertex.into(),
            vertex_hash: self.vertex_hash(setup.bindings),
        });
        self.count()
    }
    /// # Safety
    /// Here and below: the game's lists have `draws` values, and its commands are there.
    unsafe fn many_arrays(&self, mode: u32, firsts: *const i32, counts: *const i32, draws: i32) -> Done {
        if draws <= 0 {
            return Ok(());
        }
        if firsts.is_null() || counts.is_null() {
            return self.x.mistake(c"glMultiDrawArrays arrays");
        }
        let Some(setup) = self.prepare_arrays(mode) else { return self.failure() };
        for n in 0..draws {
            // SAFETY: the caller's.
            let (first, count) = unsafe { (element(firsts, n as usize), element(counts, n as usize)) };
            if count > 0 {
                self.push_draw_id(setup.program, n);
                self.draw(count as u32, 1, first as u32, 0);
            }
        }
        self.count()
    }
    unsafe fn many_elements(&self, mode: u32, counts: *const i32, kind: u32, offsets: *const u64, draws: i32, base_vertices: *const i32) -> Done {
        if draws <= 0 {
            return Ok(());
        }
        if counts.is_null() || offsets.is_null() {
            return self.x.mistake(c"multi-draw without arrays");
        }
        let Some(setup) = self.prepare_arrays(mode) else { return self.failure() };
        let indices = self.indices(kind)?;
        let b = self.index_buffer()?;
        if !b.offset.is_multiple_of(indices.bytes) {
            return Err(Status::Unavailable);
        }
        self.bind_indices(b.buffer, b.offset, indices);
        for n in 0..draws {
            // SAFETY: the caller's.
            let (count, offset) = unsafe { (element(counts, n as usize), element(offsets, n as usize)) };
            if count <= 0 {
                continue;
            }
            if !offset.is_multiple_of(indices.bytes) {
                return self.refuse(c"ialign", "misaligned multi-draw index offset");
            }
            // SAFETY: the caller's.
            let base_vertex = if base_vertices.is_null() { 0 } else { unsafe { element(base_vertices, n as usize) } };
            self.push_draw_id(setup.program, n);
            self.draw_indexed(count as u32, 1, (offset / indices.bytes) as u32, base_vertex, 0);
            self.tell(|| Drawn {
                vertices: count as u64,
                geometry: true,
                indexed: true,
                instances: 1,
                index_buffer: b.buffer.as_raw(),
                first: b.offset.wrapping_add(offset),
                count: count as u64,
                base_vertex: base_vertex.into(),
                vertex_hash: self.vertex_hash(setup.bindings),
            });
        }
        self.count()
    }
    /// NV_bindless_multi_draw_indirect, with the commands in the game's memory: each has the addresses of its buffers.
    unsafe fn bindless_elements(&self, mode: u32, kind: u32, commands: *const u8, draws: i32, stride: i32, buffers: i32) -> Done {
        /* they bind vertex buffers themselves */
        self.d.vertex_serial.set(0);
        if draws <= 0 {
            return Ok(());
        }
        if self.state(|s| s.indirect_buffer) != 0 {
            return self.refuse(c"mdi-buffer", "bindless multi-draw from an indirect buffer object");
        }
        if commands.is_null() {
            return self.x.mistake(c"bindless multi-draw without commands");
        }
        let stride = if stride != 0 { stride as isize } else { 24 + NAMED as isize * (1 + buffers as isize) };
        let Some(setup) = self.prepare(mode) else { return self.failure() };
        let indices = self.indices(kind)?;
        for n in 0..draws {
            let command = commands.wrapping_offset(n as isize * stride);
            // SAFETY: the caller's; likewise below.
            let ([count, instances, first, base_vertex, base_instance], b) = unsafe { (read::<[u32; 5]>(command, 0), read::<Named>(command, 24)) };
            let Some(b) = self.by_address(b.address, b.length) else { return self.refuse(c"mdi-index", "bindless index address not resolvable") };
            if !b.offset.is_multiple_of(indices.bytes) {
                return Err(Status::Unavailable);
            }
            self.bind_indices(b.buffer, b.offset, indices);
            let (mut named, mut hash) = (0, HASH);
            for v in 0..buffers.max(0) as usize {
                // SAFETY: as above.
                let v = unsafe { read::<Named>(command, 24 + NAMED * (1 + v)) };
                let Some(found) = self.by_address(v.address, v.length) else { return self.refuse(c"mdi-vertex", "bindless vertex address not resolvable") };
                let binding = v.index & 15;
                if setup.bindings >> binding & 1 != 0 {
                    self.bind_named(binding, &found);
                    named |= 1 << binding;
                    hash = hashed(hash, (found.buffer, found.offset), binding);
                }
            }
            for binding in bits(setup.bindings & !named) {
                let Some(b) = self.vertex_buffer(binding) else {
                    return self.refuse(c"mdi-binding", &format!("vertex binding {binding} named neither by the command nor by the state"));
                };
                self.bind_vertex_buffer(binding, &b);
            }
            if count == 0 || instances == 0 {
                continue;
            }
            self.push_draw_id(setup.program, n);
            self.draw_indexed(count, instances, first, base_vertex as i32, base_instance);
            self.tell(|| Drawn {
                vertices: u64::from(count) * u64::from(instances),
                geometry: true,
                indexed: true,
                instances,
                index_buffer: b.buffer.as_raw(),
                first: b.offset + u64::from(first) * indices.bytes,
                count: count.into(),
                base_vertex: (base_vertex as i32).into(),
                vertex_hash: hash,
            });
        }
        self.count()
    }
    fn bind_named(&self, binding: u32, b: &Bytes) {
        let stride = self.state(|s| s.bindings[binding as usize].stride).into();
        self.bind_vertex_buffer(binding, &VertexBuffer { buffer: b.buffer, offset: b.offset, stride });
    }
    unsafe fn bindless_arrays(&self, mode: u32, commands: *const u8, draws: i32, stride: i32, buffers: i32) -> Done {
        self.d.vertex_serial.set(0);
        if draws <= 0 {
            return Ok(());
        }
        if commands.is_null() || self.state(|s| s.indirect_buffer) != 0 {
            return self.refuse(c"mdai", "bindless array multi-draw form");
        }
        let stride = if stride != 0 { stride as isize } else { 16 + NAMED as isize * buffers as isize };
        let Some(setup) = self.prepare_arrays(mode) else { return self.failure() };
        for n in 0..draws {
            let command = commands.wrapping_offset(n as isize * stride);
            // SAFETY: the caller's; likewise below.
            let [count, instances, first, base_instance] = unsafe { read::<[u32; 4]>(command, 0) };
            for v in 0..buffers.max(0) as usize {
                // SAFETY: as above.
                let v = unsafe { read::<Named>(command, 16 + NAMED * v) };
                self.bind_named(v.index & 15, &self.by_address(v.address, v.length).ok_or(Status::Unavailable)?);
            }
            if count == 0 || instances == 0 {
                continue;
            }
            self.push_draw_id(setup.program, n);
            self.draw(count, instances, first, base_instance);
            self.tell(|| Drawn { vertices: u64::from(count) * u64::from(instances), ..Drawn::default() });
        }
        self.count()
    }
    fn dispatch(&self, [x, y, z]: [u32; 3]) -> Done {
        let program = self.c.programs().program(self.state(|s| s.program));
        // SAFETY: a program that lives, or none; a copy.
        let Some(name) = unsafe { program.as_ref() }.filter(|p| p.linked && p.compute).map(|p| p.name) else {
            return self.x.mistake(c"dispatch without a linked compute program");
        };
        let (gpu, cmd) = (&self.x.gpu, self.cmd());
        self.end_pass(Some(c"dispatch"));
        // SAFETY: a linked program of this executor.
        let pipeline = unsafe { self.work().compute_pipeline(program) };
        if pipeline == vk::Pipeline::null() {
            return Err(Status::Unavailable);
        }
        if self.drawing(|d| std::mem::replace(&mut d.pipeline, pipeline)) != pipeline {
            call!(gpu.CmdBindPipeline(cmd, vk::PipelineBindPoint::COMPUTE, pipeline));
        }
        /* its sets are not those of the draws: all of them are bound for this, and for the next draw */
        self.drawing(|d| d.layout = vk::PipelineLayout::null());
        let bound = self.bind_descriptors(program, vk::PipelineBindPoint::COMPUTE);
        self.drawing(|d| (d.layout, d.sets) = Default::default());
        bound.map_err(|_| Status::Unavailable)?;
        call!(gpu.CmdDispatch(cmd, x, y, z));
        self.x.stats(|s| s.draws += 1);
        if self.watch() & TEXT != 0 {
            self.text(&format!("dispatch program {name} ({x}, {y}, {z})"));
        }
        Ok(())
    }
}
/* the bits of `Look::flags` */
const CLIP_SHIFT: u32 = 20;
const CONSTANT: u32 = 1 << 31;
/// # Safety
/// The game has one there.
unsafe fn read<T: Copy>(from: *const u8, at: usize) -> T {
    // SAFETY: the caller's.
    unsafe { from.add(at).cast::<T>().read_unaligned() }
}

type Host = state::Shared;
commands! { Host:
    glDrawElements = |c, a, _r| c.elements(a.u(0), a.u(1), a.u(2), a.i[3], 1, 0);
    glDrawElementsInstanced = |c, a, _r| c.elements(a.u(0), a.u(1), a.u(2), a.i[3], a.u(4), 0);
    glDrawElementsBaseVertex = |c, a, _r| c.elements(a.u(0), a.u(1), a.u(2), a.i[3], 1, a.int(4));
    glDrawElementsInstancedBaseVertex = |c, a, _r| c.elements(a.u(0), a.u(1), a.u(2), a.i[3], a.u(4), a.int(5));
    glDrawRangeElements = |c, a, _r| c.elements(a.u(0), a.u(3), a.u(4), a.i[5], 1, 0);
    glMultiDrawElementsBaseVertex = |c, a, _r| c.many_elements(a.u(0), a.at(1), a.u(2), a.at(3), a.int(4), a.at(5));
    glMultiDrawElements = |c, a, _r| c.many_elements(a.u(0), a.at(1), a.u(2), a.at(3), a.int(4), ptr::null());
    glMultiDrawArrays = |c, a, _r| c.many_arrays(a.u(0), a.at(1), a.at(2), a.int(3));
    glMultiDrawElementsIndirectBindlessNV = |c, a, _r| c.bindless_elements(a.u(0), a.u(1), a.at(2), a.int(3), a.int(4), a.int(5));
    glMultiDrawArraysIndirectBindlessNV = |c, a, _r| c.bindless_arrays(a.u(0), a.at(1), a.int(2), a.int(3), a.int(4));
    glDispatchCompute = |c, a, _r| c.dispatch([a.u(0), a.u(1), a.u(2)]);
}
