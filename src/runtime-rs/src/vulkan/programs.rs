//! The guest's shaders and programs: what they are made of, their uniforms, layouts and pipelines (`vk_gl_program.cpp` is
//! the C++ version).
//!
//! OpenGL joins the stages of a program by name, gives its loose uniforms one numbering for all stages and lets every state
//! change at any time; Vulkan wants all of that decided when a pipeline is made. A program is linked here as OpenGL says,
//! and its pipelines are made when a draw first needs them.
//!
//! C++ knows a shader or a program by a pointer to its first part, which is good until it is deleted. Nothing here stays
//! borrowed across a call of the backend, which may come back.
use super::{
    ahead::{self, Ticket},
    gpu::{Failed, Gpu},
    images::{Executor, View},
    objects::Map,
};
use crate::shaders::{self, Module, Rules, Stage, glslang, interface, reflect};
use ash::vk;
use std::{
    cell::{Cell, RefCell, UnsafeCell},
    collections::{BTreeMap, HashMap},
    env, fmt, fs, ptr,
    rc::Rc,
    time::Instant,
};

pub const STAGES: usize = 6;
pub const VERTEX: usize = 0;
const TESSELLATION_CONTROL: usize = 1;
const FRAGMENT: usize = 4;
const COMPUTE: usize = 5;
#[rustfmt::skip]
const EVERY: [(Stage, vk::ShaderStageFlags, &str); STAGES] = [
    (Stage::Vertex, vk::ShaderStageFlags::VERTEX, "vert"),
    (Stage::TessellationControl, vk::ShaderStageFlags::TESSELLATION_CONTROL, "tesc"),
    (Stage::TessellationEvaluation, vk::ShaderStageFlags::TESSELLATION_EVALUATION, "tese"),
    (Stage::Geometry, vk::ShaderStageFlags::GEOMETRY, "geom"),
    (Stage::Fragment, vk::ShaderStageFlags::FRAGMENT, "frag"),
    (Stage::Compute, vk::ShaderStageFlags::COMPUTE, "comp"),
];
/// The stage of an OpenGL shader type.
fn stage_of(kind: u32) -> usize {
    match kind {
        0x8B31 => VERTEX,
        0x8E88 => TESSELLATION_CONTROL,
        0x8E87 => 2,
        0x8DD9 => 3,
        0x8B30 => FRAGMENT,
        _ => COMPUTE,
    }
}
/* the descriptor sets of a program (vk_glsl.h) */
const SETS: usize = 4;
const UNIFORMS: usize = 0;
const BINDLESS: usize = 1;
const UNITS: usize = 2;
const STORAGE: usize = 3;
/// The binding of the first stage's loose uniforms, after those of the game's 16 blocks.
const LOOSE: u32 = 16;
const STORAGE_BLOCKS: u32 = 16;
/// Uniform locations, as many as a driver gives.
const LOCATIONS: usize = 65536;
/// The scalar types of `BaseType`.
pub mod base {
    pub const FLOAT: u32 = 0;
    pub const INT: u32 = 1;
    pub const UINT: u32 = 2;
    pub const BOOL: u32 = 3;
    pub const OTHER: u32 = 7;
}

/* ---- what is shared with C++ */
/// `Span` of `vk_gl.h`.
#[repr(C)]
pub struct Span<T> {
    data: *const T,
    count: u64,
}
impl<T> Span<T> {
    /// Good for as long as the values stay where they are.
    fn of(values: &[T]) -> Self {
        Self { data: values.as_ptr(), count: values.len() as u64 }
    }
    pub fn list(&self) -> &[T] {
        // SAFETY: what is behind keeps the values as long as they are shown here.
        unsafe { list(self.data, self.count as usize) }
    }
}
/// `Shader` of `vk_gl.h`.
#[repr(C)]
pub struct ShaderState {
    name: u32,
    pub kind: u32,
    pub source: Span<u8>,
    pub log: Span<u8>,
    compiled: bool,
}
/// `ProgramUnit`: a texture or image unit, or some in a row.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Unit {
    pub binding: u32,
    pub kind: u32,
    pub dim: u32,
    pub arrayed: bool,
    pub shadow: bool,
    pub base: u32,
    pub count: u32,
}
/// `UniformDest`: where a uniform is in the block of a stage.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Place {
    stage: u32,
    offset: u32,
    base: u32,
    components: u32,
    columns: u32,
    array_stride: u32,
    matrix_stride: u32,
}
/// `Program` of `vk_gl.h`.
#[repr(C)]
pub struct ProgramState {
    pub name: u32,
    pub linked: bool,
    pub validated: bool,
    pub compute: bool,
    pub uses_bindless: bool,
    pub uses_draw_id: bool,
    pub writes_clip: bool,
    /* of the temporal stage */
    pub role: u8,
    pub known: bool,
    pub uniform_count: u32,
    pub vertex_inputs: u32,
    pub push_stages: vk::ShaderStageFlags,
    pub generation: u64,
    pub role_hash: u64,
    pub fragment_hash: u64,
    pub attached: Span<*const ShaderState>,
    pub log: Span<u8>,
    pub set_layouts: [vk::DescriptorSetLayout; SETS],
    pub layout: vk::PipelineLayout,
    pub uniform_blocks: Span<u32>,
    pub loose_stages: Span<u32>,
    pub storage_blocks: Span<u32>,
    pub units: Span<Unit>,
    pub block_bytes: [u32; LOOSE as usize],
    pub loose: [*const u8; STAGES],
    pub loose_bytes: [u32; STAGES],
    pub loose_dirty: [Cell<bool>; STAGES],
    pub input_base: [u32; 32],
    pub input_head: [u8; 32],
    pub input_span: [u8; 32],
    /// What the draws keep of it; there once it is linked.
    pub draws: *mut super::draws::Kept,
}
const _: () = assert!(size_of::<ShaderState>() == 48 && size_of::<Unit>() == 24 && size_of::<ProgramState>() == 528);
/// `ProgramState` of `vk_gl.h`: the programs of an executor.
#[repr(C)]
pub struct Shared {
    programs: Option<Box<Programs>>,
    cache: vk::PipelineCache,
    compile_ms: f64,
    pipeline_ms: f64,
    pipelines: u64,
    /// The driver refused the pipeline last asked for.
    refused: bool,
}
const _: () = assert!(size_of::<Shared>() == 48);
impl Shared {
    /// The driver's cache, and how many pipelines were made.
    pub fn made(&self) -> (vk::PipelineCache, u64) {
        (self.cache, self.pipelines)
    }
    pub fn set_cache(&mut self, cache: vk::PipelineCache) {
        self.cache = cache;
    }
}
/// `BlendState`.
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
pub struct Blend {
    pub enable: bool,
    pub source: u32,
    pub target: u32,
    pub source_alpha: u32,
    pub target_alpha: u32,
    pub equation: u32,
    pub equation_alpha: u32,
    pub mask: u8,
}
/// `fgo_vk_pipeline` of `vk_gl_rust.cpp`: what of OpenGL's state is part of a pipeline.
#[repr(C)]
pub struct Description {
    pub key: *const u8,
    pub key_bytes: u64,
    pub bindings: *const vk::VertexInputBindingDescription,
    pub attributes: *const vk::VertexInputAttributeDescription,
    pub binding_count: u32,
    pub attribute_count: u32,
    pub topology: vk::PrimitiveTopology,
    pub patch_points: u32,
    pub color_count: u32,
    pub colors: [vk::Format; 8],
    pub depth: vk::Format,
    pub stencil: vk::Format,
    pub blend: [Blend; 8],
    pub polygon: u32,
    pub clip_mask: u32,
    /// Vertex inputs fetched as whole numbers that the vertex stage makes floats of.
    pub unsigned: u32,
    pub signed: u32,
    pub alpha_to_coverage: bool,
    pub depth_clamp: bool,
    /// Diagnostic: the fragment stage only writes a constant.
    pub constant: bool,
    pub zero: u8,
}
const _: () = assert!(size_of::<Description>() == 32 + 5 * 4 + 40 + 8 * 32 + 20);
/* what the device can (`View::can`) */
const DEPTH_CLAMP: u32 = 1;
pub const DEPTH_BOUNDS: u32 = 2;
pub const DYNAMIC_BLEND: u32 = 4;
const BUFFER_FLOAT_ADD: u32 = 8;
const FLOAT_ATOMICS: u32 = 16;
pub const POLYGON_LINES: u32 = 32;
pub const WIDE_LINES: u32 = 64;
pub const BYTE_INDICES: u32 = 128;
pub const PRECISE_OCCLUSION: u32 = 256;
pub const PIPELINE_STATISTICS: u32 = 512;
pub const MEMORY_BUDGET: u32 = 1024;

/// The length OpenGL gives for a text: with its zero, or 0 for none.
fn length(text: &Span<u8>) -> i32 {
    if text.count == 0 { 0 } else { text.count as i32 + 1 }
}
const DELETE_STATUS: u32 = 0x8B80;
const INFO_LOG_LENGTH: u32 = 0x8B84;
impl ShaderState {
    /// `glGetShaderiv`.
    pub fn value(&self, name: u32) -> Option<i32> {
        Some(match name {
            0x8B81 => self.compiled.into(),
            INFO_LOG_LENGTH => length(&self.log),
            0x8B4F => self.kind as i32,
            DELETE_STATUS => 0,
            0x8B88 => length(&self.source),
            _ => return None,
        })
    }
}
impl ProgramState {
    /// `glGetProgramiv`.
    pub fn value(&self, name: u32) -> Option<i32> {
        Some(match name {
            0x8B82 => self.linked.into(),
            0x8B83 => self.validated.into(),
            INFO_LOG_LENGTH => length(&self.log),
            0x8B85 => self.attached.count as i32,
            0x8B86 => self.uniform_count as i32,
            DELETE_STATUS => 0,
            _ => return None,
        })
    }
}

/* ---- what is behind */
/// C++ has the address of `state`, the first field.
#[repr(C)]
struct Shader {
    state: UnsafeCell<ShaderState>,
    source: RefCell<Vec<u8>>,
    log: RefCell<String>,
    module: RefCell<Option<Rc<Module>>>,
    /// It is being translated: `compiled` is only what is hoped for.
    awaited: RefCell<Option<Ticket>>,
}
struct Uniform {
    name: String,
    location: Option<u32>,
    count: u32,
    places: Vec<Place>,
}
/// The loose uniforms of a stage. C++ reads them.
struct Block(ptr::NonNull<[u8]>);
impl Block {
    fn new(bytes: usize) -> Self {
        Self(Box::leak(vec![0; bytes].into_boxed_slice()).into())
    }
    fn bytes(&mut self) -> &mut [u8] {
        // SAFETY: the box's, until `drop`; C++ does not read it during a call.
        unsafe { self.0.as_mut() }
    }
}
impl Drop for Block {
    fn drop(&mut self) {
        // SAFETY: from a box, once.
        drop(unsafe { Box::from_raw(self.0.as_ptr()) });
    }
}
/// What linking finds. C++ reads the lists.
#[derive(Default)]
struct Linked {
    stages: [Option<Rc<Module>>; STAGES],
    uniforms: Vec<Uniform>,
    /// The uniform of each location.
    located: Vec<Option<u32>>,
    blocks: [Option<Block>; STAGES],
    uniform_blocks: Vec<u32>,
    loose_stages: Vec<u32>,
    storage_blocks: Vec<u32>,
    units: Vec<Unit>,
}
/// What the driver made for a program.
#[derive(Default)]
struct Made {
    modules: [vk::ShaderModule; STAGES],
    /// Vertex stages with some inputs as whole numbers, by the two masks.
    converted: BTreeMap<[u32; 2], vk::ShaderModule>,
    /// Null: the driver refused it.
    pipelines: HashMap<Box<[u8]>, vk::Pipeline>,
    compute: vk::Pipeline,
    layout: vk::PipelineLayout,
    /// Its own ones.
    sets: Vec<vk::DescriptorSetLayout>,
}
impl Made {
    fn destroy(self, gpu: &Gpu) {
        for module in self.modules.into_iter().chain(self.converted.into_values()) {
            gpu.destroy_shader(module);
        }
        for pipeline in self.pipelines.into_values().chain([self.compute]) {
            gpu.destroy_pipeline(pipeline);
        }
        gpu.destroy_pipeline_layout(self.layout);
        for set in self.sets {
            gpu.destroy_descriptor_set_layout(set);
        }
    }
}
/// C++ has the address of `state`, the first field.
#[repr(C)]
struct Program {
    state: UnsafeCell<ProgramState>,
    attached: RefCell<Vec<Rc<Shader>>>,
    /// Their addresses, for C++.
    shown: RefCell<Vec<*const ShaderState>>,
    /// It is linked at its first use: `linked` is only what is hoped for.
    awaited: Cell<bool>,
    log: RefCell<String>,
    linked: RefCell<Linked>,
    made: RefCell<Made>,
}
/// All of an executor's.
pub struct Programs {
    shaders: RefCell<Map<u32, Rc<Shader>>>,
    programs: RefCell<Map<u32, Rc<Program>>>,
    /// The fragment stages that only write a constant, by the number of colours.
    constant: RefCell<BTreeMap<u32, vk::ShaderModule>>,
    /// How many programs are left for later.
    waiting: Cell<u32>,
    /// The programs whose failed pipeline is written down.
    dumped: RefCell<Vec<u32>>,
    /// Programs with stage-interface rewrites, and with converted vertex inputs.
    rewritten: Cell<u32>,
    converted: Cell<u32>,
    /// FGO_VK_TRACE_PIPELINES=1: say which pipeline is made before the driver is asked.
    trace: bool,
}
impl Default for Programs {
    fn default() -> Self {
        let trace = shaders::option("FGO_VK_TRACE_PIPELINES").is_some_and(|v| v.starts_with('1'));
        let (shaders, programs, constant, dumped) = Default::default();
        Self { shaders, programs, constant, dumped, waiting: Cell::new(0), rewritten: Cell::new(0), converted: Cell::new(0), trace }
    }
}

macro_rules! owned {
    ($owned:ident, $state:ident) => {
        impl $owned {
            /// For C++: good for the whole of it, for as long as it lives.
            fn address(self: &Rc<Self>) -> *mut $state {
                Rc::as_ptr(self).cast_mut().cast()
            }
            /// # Safety
            /// An `address` that lives.
            unsafe fn of<'a>(state: *const $state) -> &'a Self {
                // SAFETY: `address` is the whole one's.
                unsafe { &*state.cast::<Self>() }
            }
            /// Its state: a copy of what is wanted, or one change.
            fn with<T>(&self, f: impl FnOnce(&mut $state) -> T) -> T {
                // SAFETY: one thread, and `f` calls nothing that comes back here.
                f(unsafe { &mut *self.state.get() })
            }
        }
    };
}
owned!(Shader, ShaderState);
owned!(Program, ProgramState);

impl Shader {
    fn new(name: u32, kind: u32) -> Rc<Self> {
        let state = ShaderState { name, kind, source: Span::of(&[]), log: Span::of(&[]), compiled: false };
        Rc::new(Self {
            state: UnsafeCell::new(state),
            source: RefCell::default(),
            log: RefCell::default(),
            module: RefCell::default(),
            awaited: RefCell::default(),
        })
    }
    fn stage(&self) -> usize {
        stage_of(self.with(|s| s.kind))
    }
    fn translated(&self, rules: &Rules) -> Module {
        shaders::compile(EVERY[self.stage()].0, &String::from_utf8_lossy(&self.source.borrow()), rules)
    }
}
impl Program {
    fn new(name: u32) -> Rc<Self> {
        // SAFETY: numbers, null pointers and handles, and false.
        let state = ProgramState { name, ..unsafe { std::mem::zeroed() } };
        Rc::new(Self {
            state: UnsafeCell::new(state),
            attached: RefCell::default(),
            shown: RefCell::default(),
            awaited: Cell::new(false),
            log: RefCell::default(),
            linked: RefCell::default(),
            made: RefCell::default(),
        })
    }
    fn name(&self) -> u32 {
        self.with(|p| p.name)
    }
    fn say(&self, log: String) {
        *self.log.borrow_mut() = log;
        let log = Span::of(self.log.borrow().as_bytes());
        self.with(|p| p.log = log);
    }
    /// Nothing of what a link found out stays.
    fn forget_link(&self) {
        self.with(|p| {
            // SAFETY: as in `new`.
            let new = ProgramState { generation: p.generation, ..unsafe { std::mem::zeroed() } };
            let old = std::mem::replace(p, new);
            (p.name, p.validated, p.attached, p.log, p.draws) = (old.name, old.validated, old.attached, old.log, old.draws);
            (p.role, p.known, p.role_hash, p.fragment_hash) = (old.role, old.known, old.role_hash, old.fragment_hash);
        });
    }
    fn change_attached(&self, change: impl FnOnce(&mut Vec<Rc<Shader>>)) {
        change(&mut self.attached.borrow_mut());
        *self.shown.borrow_mut() = self.attached.borrow().iter().map(|s| s.address().cast_const()).collect();
        let shown = Span::of(&self.shown.borrow()[..]);
        self.with(|p| p.attached = shown);
    }
    /// Its shaders, as the files of a run name them.
    fn sources(&self) -> String {
        let hash = |s: &Shader| s.source.borrow().iter().fold(0xcbf2_9ce4_8422_2325, |h: u64, b| (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3));
        self.attached.borrow().iter().map(|s| format!(" {:04x}_{:016x}", s.with(|s| s.kind), hash(s))).collect()
    }
}
impl Linked {
    fn uniform(&self, name: &str) -> Option<&Uniform> {
        self.uniforms.iter().find(|u| u.name == name)
    }
    /// `name` or `name[3]`.
    fn location(&self, name: &str) -> Option<i32> {
        let (name, element) = match name.split_once('[') {
            Some((name, rest)) => {
                let digits: String = rest.strip_suffix(']')?.chars().take_while(char::is_ascii_digit).collect();
                (name, if digits.is_empty() { 0 } else { digits.parse().ok()? })
            }
            None => (name, 0),
        };
        let u = self.uniform(name).filter(|u| element < u.count)?;
        Some((u.location? + element) as i32)
    }
    /// The capabilities a stage declares ask for a feature the device does not have.
    fn wants(&self, can: u32) -> Result<(), String> {
        const FLOAT64_ADD: u32 = 6034;
        const FLOAT16_ADD: u32 = 6095;
        for capability in self.stages.iter().flatten().flat_map(|m| m.capabilities()) {
            if capability == shaders::FLOAT32_ATOMIC_ADD && can & BUFFER_FLOAT_ADD == 0 {
                return Err("the shader adds to float32 buffers atomically and this device has no shaderBufferFloat32AtomicAdd".into());
            }
            if [FLOAT64_ADD, FLOAT16_ADD].contains(&capability) && can & FLOAT_ATOMICS == 0 {
                return Err("the shader adds to floats atomically and this device has no VK_EXT_shader_atomic_float".into());
            }
        }
        Ok(())
    }
    /// OpenGL matches the stages' interfaces by name, Vulkan by location: the inputs take their outputs' locations.
    fn join(&mut self) -> Result<(), String> {
        let mut before: Option<Rc<Module>> = None;
        for m in self.stages[..COMPUTE].iter_mut().flatten() {
            if let Some(from) = &before {
                let outputs: Vec<_> = from.reflection.outputs.iter().map(|o| (&*o.name, o.location)).collect();
                let moves = |i: &reflect::Interface| i.location.is_some() && i.location_word != 0;
                let list = shaders::joined(&outputs, m.reflection.inputs.iter().filter(|i| moves(i)).map(|i| &*i.name));
                let mut list = list.into_iter();
                let places: Vec<_> = m.reflection.inputs.iter().map(|i| if moves(i) { list.next() } else { None }).collect();
                if m.reflection.inputs.iter().zip(&places).any(|(i, place)| place.is_some() && *place != i.location) {
                    let m = Rc::make_mut(m);
                    for (input, place) in m.reflection.inputs.iter_mut().zip(places).filter(|(_, place)| place.is_some()) {
                        *m.words.get_mut(input.location_word).ok_or("interface: interface patch outside module\n")? = place.unwrap_or_default();
                        input.location = place;
                    }
                }
            }
            before = Some(m.clone());
        }
        Ok(())
    }
    /// One uniform per name for all stages. Those with a location of their own keep it, the others get the first free ones.
    fn number(&mut self) -> Result<(), String> {
        for (at, m) in self.stages.iter().enumerate() {
            let Some(r) = m.as_ref().map(|m| &m.reflection) else { continue };
            if r.loose_size != 0 {
                self.loose_stages.push(at as u32);
                self.blocks[at] = Some(Block::new(r.loose_size as usize));
            }
            for u in r.uniforms.iter().filter(|u| u.base != base::OTHER) {
                let own = u.explicit_location.and_then(|l| u32::try_from(l).ok());
                let place = Place {
                    stage: at as u32,
                    offset: u.offset,
                    base: u.base,
                    components: u.components,
                    columns: u.columns,
                    array_stride: u.array_stride,
                    matrix_stride: u.matrix_stride,
                };
                match self.uniforms.iter_mut().find(|known| known.name == u.name) {
                    Some(known) => {
                        known.location = own.or(known.location);
                        known.places.push(place);
                    }
                    None => self.uniforms.push(Uniform { name: u.name.clone(), location: own, count: u.array.max(1), places: vec![place] }),
                }
            }
        }
        let mut used = vec![false; LOCATIONS];
        for u in &self.uniforms {
            let Some(at) = u.location.map(|l| l as usize) else { continue };
            used.get_mut(at..at + u.count as usize).ok_or("a uniform location above 65535")?.fill(true);
        }
        let mut next = 0;
        for u in self.uniforms.iter_mut().filter(|u| u.location.is_none()) {
            let count = u.count as usize;
            loop {
                let room = used.get_mut(next..next + count).ok_or("no room for the uniforms")?;
                if !room.contains(&true) {
                    room.fill(true);
                    break;
                }
                next += 1;
            }
            u.location = Some(next as u32);
            next += count;
        }
        for (n, u) in self.uniforms.iter().enumerate() {
            let at = u.location.unwrap_or_default() as usize;
            let end = at + u.count as usize;
            if self.located.len() < end {
                self.located.resize(end, None);
            }
            self.located[at..end].fill(Some(n as u32));
        }
        Ok(())
    }
    /// The blocks and units the stages read; the size of each uniform block.
    fn bind(&mut self) -> Result<[u32; LOOSE as usize], String> {
        fn add(list: &mut Vec<u32>, binding: u32) {
            if !list.contains(&binding) {
                list.push(binding);
            }
        }
        let mut bytes = [0; LOOSE as usize];
        for d in self.stages.iter().flatten().flat_map(|m| &m.reflection.descriptors) {
            match d.set as usize {
                UNIFORMS if d.binding < LOOSE => {
                    if d.count != 1 {
                        return Err("an array of uniform blocks".into());
                    }
                    add(&mut self.uniform_blocks, d.binding);
                    let bytes = &mut bytes[d.binding as usize];
                    *bytes = d.size.max(*bytes);
                }
                STORAGE if d.count != 1 => return Err("an array of storage blocks".into()),
                STORAGE if d.binding >= STORAGE_BLOCKS => return Err("a storage block above the 16 bindings".into()),
                STORAGE => add(&mut self.storage_blocks, d.binding),
                UNITS => match self.units.iter().find(|u| u.binding == d.binding) {
                    Some(u) if (u.kind, u.dim, u.arrayed) != (d.kind, d.dim, d.arrayed) => return Err("one texture unit used with two sampler types".into()),
                    Some(_) => {}
                    None if d.count == 0 => return Err("a runtime-sized sampler array".into()),
                    None => {
                        let reflect::Descriptor { binding, kind, count, dim, arrayed, shadow, base, .. } = *d;
                        self.units.push(Unit { binding, kind, dim, arrayed, shadow, base, count });
                    }
                },
                _ => {}
            }
        }
        self.uniform_blocks.sort_unstable();
        self.storage_blocks.sort_unstable();
        Ok(bytes)
    }
}
/// One value of the game's, as the shader's type has it.
fn converted(from: u32, to: u32, v: u32) -> u32 {
    use base::{BOOL, FLOAT, UINT};
    match (from, to) {
        _ if from == to => v,
        (FLOAT, BOOL) => (f32::from_bits(v) != 0.0).into(),
        (_, BOOL) => (v != 0).into(),
        (UINT, FLOAT) => (v as f32).to_bits(),
        (_, FLOAT) => (v as i32 as f32).to_bits(),
        (FLOAT, _) => f32::from_bits(v) as i32 as u32,
        _ => v,
    }
}
/// Writes elements from `element` on; whether anything is another value now.
fn write(block: &mut [u8], place: &Place, element: usize, from: (u32, usize), data: &[u8]) -> bool {
    let (base, components) = from;
    let (own, stride) = (place.components as usize, place.array_stride as usize);
    let start = place.offset as usize + element * stride;
    let same = place.base == base && own == components;
    /* vectors side by side, as the game has them */
    if same
        && (data.len() == components * 4 || stride == components * 4)
        && let Some(room) = block.get_mut(start..start + data.len())
    {
        let changed = *room != *data;
        if changed {
            room.copy_from_slice(data);
        }
        return changed;
    }
    let mut changed = false;
    for (n, value) in data.chunks_exact(components * 4).enumerate() {
        let at = start + n * stride;
        let Some(room) = block.get_mut(at..at + own.min(components) * 4) else { break };
        for (to, v) in room.as_chunks_mut::<4>().0.iter_mut().zip(value.as_chunks::<4>().0) {
            let v = converted(base, place.base, u32::from_le_bytes(*v)).to_le_bytes();
            changed |= *to != v;
            *to = v;
        }
    }
    changed
}

/* ---- without the device */
impl Programs {
    /// # Safety
    /// The view of a live executor, on its thread, between `init` and `shutdown`.
    pub unsafe fn of(v: &View) -> &Self {
        // SAFETY: the caller's; the box is in place, and only `shutdown` takes it out.
        unsafe { (*v.programs).programs.as_deref().expect("no programs") }
    }
    pub fn shader(&self, name: u32) -> *mut ShaderState {
        self.shaders.borrow().get(&name).map_or(ptr::null_mut(), Shader::address)
    }
    pub fn create_shader(&self, name: u32, kind: u32) {
        self.shaders.borrow_mut().insert(name, Shader::new(name, kind));
    }
    /// The programs it is attached to keep it.
    pub fn delete_shader(&self, name: u32) -> bool {
        self.shaders.borrow_mut().remove(&name).is_some()
    }
    pub fn program(&self, name: u32) -> *mut ProgramState {
        self.programs.borrow().get(&name).map_or(ptr::null_mut(), Program::address)
    }
    /// Some programs are not linked yet (`Work::settle`).
    pub fn waiting(&self) -> bool {
        self.waiting.get() != 0
    }
    pub fn create(&self, name: u32) {
        self.programs.borrow_mut().insert(name, Program::new(name));
    }
    /// By name, as many as there is room for; how many there are.
    pub fn list(&self, out: &mut [*mut ProgramState]) -> usize {
        let programs = self.programs.borrow();
        let mut names: Vec<_> = programs.keys().copied().collect();
        names.sort_unstable();
        out.iter_mut().zip(&names).for_each(|(out, name)| *out = programs[name].address());
        names.len()
    }
    /// False: it is attached already.
    ///
    /// # Safety
    /// Here and below: programs and shaders that live, on their thread.
    pub unsafe fn attach(&self, p: *mut ProgramState, shader: u32) -> bool {
        // SAFETY: the caller's.
        let p = unsafe { Program::of(p) };
        let Some(s) = self.shaders.borrow().get(&shader).cloned() else { return false };
        let new = !p.attached.borrow().iter().any(|a| Rc::ptr_eq(a, &s));
        if new {
            p.change_attached(|list| list.push(s));
        }
        new
    }
}
/// # Safety
/// As `Programs::attach`.
pub unsafe fn set_source(s: *mut ShaderState, text: &[u8]) {
    // SAFETY: the caller's.
    let s = unsafe { Shader::of(s) };
    *s.source.borrow_mut() = text.to_vec();
    let text = Span::of(&s.source.borrow()[..]);
    s.with(|s| s.source = text);
}
/// # Safety
/// As `Programs::attach`.
pub unsafe fn detach(p: *mut ProgramState, shader: u32) {
    // SAFETY: the caller's.
    unsafe { Program::of(p) }.change_attached(|list| list.retain(|s| s.with(|s| s.name) != shader));
}
/// -1: there is none.
///
/// # Safety
/// As `Programs::attach`.
pub unsafe fn uniform_location(p: *const ProgramState, name: &str) -> i32 {
    // SAFETY: the caller's.
    unsafe { Program::of(p) }.linked.borrow().location(name).unwrap_or(-1)
}
/// Its first place, and how many elements it has.
///
/// # Safety
/// As `Programs::attach`.
pub unsafe fn uniform_place(p: *const ProgramState, name: &str) -> Option<(Place, u32)> {
    // SAFETY: the caller's.
    let linked = unsafe { Program::of(p) }.linked.borrow();
    linked.uniform(name).map(|u| (u.places[0], u.count))
}
/// The numbers of a uniform as the game last set them, as many as there is room for; how many there were.
///
/// # Safety
/// As `Programs::attach`.
pub unsafe fn loose_floats(p: *const ProgramState, name: &str, out: &mut [f32]) -> usize {
    // SAFETY: the caller's; a block has the bytes it says.
    let Some((place, count)) = (unsafe { uniform_place(p, name) }) else { return 0 };
    let stage = place.stage as usize;
    let (block, bytes) = unsafe { ((*p).loose[stage], (*p).loose_bytes[stage]) };
    let stride = if place.array_stride != 0 { place.array_stride } else { place.components * 4 };
    let offsets = (0..count).flat_map(|n| (0..place.components).map(move |c| place.offset + n * stride + c * 4));
    let there = offsets.take_while(|at| at + 4 <= bytes);
    // SAFETY: within the block, as was just looked at.
    out.iter_mut().zip(there).map(|(to, at)| *to = unsafe { block.add(at as usize).cast::<f32>().read_unaligned() }).count()
}
/// `count` values of 1 to 4 components from a location on. False: no uniform is there.
///
/// # Safety
/// As `Programs::attach`; `data` has the values.
pub unsafe fn set_uniform(p: *mut ProgramState, location: u32, count: u32, components: u32, base: u32, data: *const u8) -> bool {
    // SAFETY: the caller's.
    let p = unsafe { Program::of(p) };
    let mut linked = p.linked.borrow_mut();
    let Linked { uniforms, located, blocks, .. } = &mut *linked;
    let Some(u) = located.get(location as usize).copied().flatten().map(|n| &uniforms[n as usize]) else { return false };
    let element = location - u.location.unwrap_or_default();
    let (count, components) = (count.min(u.count - element) as usize, components as usize);
    // SAFETY: the caller's.
    let data = unsafe { std::slice::from_raw_parts(data, count * components * 4) };
    for place in &u.places {
        let stage = place.stage as usize;
        if let Some(block) = &mut blocks[stage]
            && write(block.bytes(), place, element as usize, (base, components), data)
        {
            p.with(|p| p.loose_dirty[stage].set(true));
        }
    }
    true
}

/* ---- with the device */
fn factor(f: u32) -> vk::BlendFactor {
    use vk::BlendFactor as B;
    match f {
        0 => B::ZERO,
        0x0300 => B::SRC_COLOR,
        0x0301 => B::ONE_MINUS_SRC_COLOR,
        0x0302 => B::SRC_ALPHA,
        0x0303 => B::ONE_MINUS_SRC_ALPHA,
        0x0304 => B::DST_ALPHA,
        0x0305 => B::ONE_MINUS_DST_ALPHA,
        0x0306 => B::DST_COLOR,
        0x0307 => B::ONE_MINUS_DST_COLOR,
        0x0308 => B::SRC_ALPHA_SATURATE,
        0x8001 => B::CONSTANT_COLOR,
        0x8002 => B::ONE_MINUS_CONSTANT_COLOR,
        0x8003 => B::CONSTANT_ALPHA,
        0x8004 => B::ONE_MINUS_CONSTANT_ALPHA,
        0x88F9 => B::SRC1_COLOR,
        0x88FA => B::ONE_MINUS_SRC1_COLOR,
        0x8589 => B::SRC1_ALPHA,
        0x88FB => B::ONE_MINUS_SRC1_ALPHA,
        _ => B::ONE,
    }
}
fn equation(e: u32) -> vk::BlendOp {
    match e {
        0x8007 => vk::BlendOp::MIN,
        0x8008 => vk::BlendOp::MAX,
        0x800A => vk::BlendOp::SUBTRACT,
        0x800B => vk::BlendOp::REVERSE_SUBTRACT,
        _ => vk::BlendOp::ADD,
    }
}
impl Blend {
    pub fn equation(&self) -> vk::ColorBlendEquationEXT {
        vk::ColorBlendEquationEXT {
            src_color_blend_factor: factor(self.source),
            dst_color_blend_factor: factor(self.target),
            color_blend_op: equation(self.equation),
            src_alpha_blend_factor: factor(self.source_alpha),
            dst_alpha_blend_factor: factor(self.target_alpha),
            alpha_blend_op: equation(self.equation_alpha),
        }
    }
}
fn descriptor(kind: u32) -> vk::DescriptorType {
    match kind {
        reflect::kind::SAMPLED => vk::DescriptorType::COMBINED_IMAGE_SAMPLER,
        reflect::kind::TEXEL_BUFFER => vk::DescriptorType::UNIFORM_TEXEL_BUFFER,
        reflect::kind::STORAGE_IMAGE => vk::DescriptorType::STORAGE_IMAGE,
        reflect::kind::STORAGE_TEXEL_BUFFER => vk::DescriptorType::STORAGE_TEXEL_BUFFER,
        reflect::kind::STORAGE => vk::DescriptorType::STORAGE_BUFFER_DYNAMIC,
        _ => vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC,
    }
}
/// At most this many bytes, whole letters.
fn shortened(text: &str, bytes: usize) -> &str {
    &text[..text.floor_char_boundary(bytes)]
}
/// As C writes a truth value.
fn bit(v: bool) -> u32 {
    v.into()
}

/// # Safety
/// `count` values that stay, or none.
unsafe fn list<'a, T>(data: *const T, count: usize) -> &'a [T] {
    // SAFETY: the caller's.
    if count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(data, count) } }
}

/// The programs of an executor, for one call.
pub struct Work<'a> {
    x: Executor<'a>,
    shared: *mut Shared,
    all: &'a Programs,
}
impl<'a> Work<'a> {
    /// # Safety
    /// The view of a live executor, on its thread, between `init` and `shutdown`.
    pub unsafe fn new(v: &'a View) -> Self {
        // SAFETY: the caller's; the box is in place, and only `shutdown` takes it out.
        unsafe { Self { x: Executor::new(v), shared: v.programs, all: (*v.programs).programs.as_deref().expect("no programs") } }
    }
    /// What C++ reads: one change.
    fn share<T>(&self, change: impl FnOnce(&mut Shared) -> T) -> T {
        // SAFETY: the executor's, on its thread; the programs are in a box of their own.
        change(unsafe { &mut *self.shared })
    }
    /// The driver refused the pipeline asked for since `forget_refusal`.
    pub fn refused(&self) -> bool {
        self.share(|s| s.refused)
    }
    pub fn forget_refusal(&self) {
        self.share(|s| s.refused = false);
    }
    fn rules(&self) -> Rules {
        self.x.v.rules.into()
    }

    fn module(&self, words: &[u32]) -> Result<vk::ShaderModule, Failed> {
        self.x.gpu.shader_module(&vk::ShaderModuleCreateInfo::default().code(words))
    }
    /// Lets go of what the driver made, once the GPU is done with it.
    fn release(&self, p: &Program) {
        let made = p.made.take();
        p.with(|p| (p.set_layouts, p.layout) = Default::default());
        if made.layout != vk::PipelineLayout::null() {
            self.x.gpu.defer(move |gpu| made.destroy(gpu));
        }
    }

    /// # Safety
    /// Here and below, as `Programs::attach`.
    pub unsafe fn compile(&self, s: *mut ShaderState) {
        // SAFETY: the caller's.
        let s = unsafe { Shader::of(s) };
        if ahead::on() {
            if s.module.borrow().is_some() || s.awaited.borrow().is_some() {
                self.settle_all(); /* a program may still need what it was */
            }
            let source = String::from_utf8_lossy(&s.source.borrow()).into_owned();
            *s.awaited.borrow_mut() = Some(ahead::ask(EVERY[s.stage()].0, source, self.rules()));
            s.log.borrow_mut().clear();
            s.with(|s| (s.compiled, s.log) = (true, Span::of(&[])));
            return;
        }
        let begun = Instant::now();
        let m = s.translated(&self.rules());
        self.compiled(s, m, begun.elapsed().as_secs_f64() * 1000.0);
    }
    /// Waits for a shader that is being translated.
    fn finish(&self, s: &Shader) {
        let ticket = s.awaited.borrow_mut().take();
        if let Some(ticket) = ticket {
            let made = ticket.wait();
            self.compiled(s, made.module, made.ms);
        }
    }
    /// # Safety
    /// As `Programs::attach`.
    pub unsafe fn finish_shader(&self, s: *mut ShaderState) {
        // SAFETY: the caller's.
        self.finish(unsafe { Shader::of(s) });
    }
    fn compiled(&self, s: &Shader, mut m: Module, took: f64) {
        *s.log.borrow_mut() = std::mem::take(&mut m.log);
        let (log, ok) = (Span::of(s.log.borrow().as_bytes()), m.ok);
        let (name, kind) = s.with(|s| {
            (s.compiled, s.log) = (ok, log);
            (s.name, s.kind)
        });
        *s.module.borrow_mut() = ok.then(|| Rc::new(m));
        let translations = self.x.stats(|t| {
            t.stages_submitted += 1;
            t.translations += 1;
            *(if ok { &mut t.stages_compiled } else { &mut t.stages_failed }) += 1;
            t.translations
        });
        if !ok {
            self.x.note(c"compile", &format!("shader {name} (type 0x{kind:x}) failed to translate: {}", shortened(&s.log.borrow(), 300)));
        }
        let all = self.share(|s| {
            s.compile_ms += took;
            s.compile_ms
        });
        if translations == 1 || translations.is_multiple_of(100) {
            /* the cache of the player's own, then the one that came with the package */
            let (hits, misses) = shaders::cache_stats();
            eprintln!("[shader-cache] {translations} stages translated in {all:.0} ms: {hits} cache hits, {misses} misses (compiled, then stored)");
        }
    }

    pub fn delete(&self, name: u32) -> bool {
        let Some(p) = self.all.programs.borrow_mut().remove(&name) else { return false };
        self.expect(&p, false);
        self.release(&p);
        true
    }

    /* ---- linking */
    fn expect(&self, p: &Program, awaited: bool) {
        if p.awaited.replace(awaited) != awaited {
            let count = self.all.waiting.get();
            self.all.waiting.set(if awaited { count + 1 } else { count - 1 });
        }
    }
    /// Leaves the link of a new program to its first use. False: it has to be linked now.
    ///
    /// # Safety
    /// As `compile`.
    pub unsafe fn link_later(&self, p: *mut ProgramState) -> bool {
        // SAFETY: the caller's.
        let p = unsafe { Program::of(p) };
        let new = p.awaited.get() || p.with(|p| p.generation == 0);
        let later = new && p.attached.borrow().iter().any(|s| s.awaited.borrow().is_some());
        if later {
            self.expect(p, true);
            p.with(|p| p.linked = true);
        }
        later
    }
    /// Links a program that was left for later.
    ///
    /// # Safety
    /// As `compile`.
    pub unsafe fn settle(&self, p: *mut ProgramState) {
        // SAFETY: the caller's.
        let program = unsafe { Program::of(p) };
        if !program.awaited.get() {
            return;
        }
        // SAFETY: the caller's.
        unsafe { self.link(p) }
        let linked = program.with(|p| {
            p.validated &= p.linked;
            p.linked
        });
        if !linked {
            self.x.gpu.log(3, &format!("vulkan executor: the game was told that program {} is linked, and it is not", program.name()));
        }
    }
    fn settle_all(&self) {
        if self.all.waiting() {
            let all: Vec<_> = self.all.programs.borrow().values().filter(|p| p.awaited.get()).cloned().collect();
            // SAFETY: they live, and this is their thread (`new`).
            all.iter().for_each(|p| unsafe { self.settle(p.address()) });
        }
    }
    /// # Safety
    /// As `compile`.
    pub unsafe fn link(&self, p: *mut ProgramState) {
        // SAFETY: the caller's.
        let p = unsafe { Program::of(p) };
        self.expect(p, false);
        p.attached.borrow().iter().for_each(|s| self.finish(s));
        self.release(p);
        p.say(String::new());
        p.forget_link();
        p.with(|p| p.generation += 1);
        self.x.stats(|t| t.programs_submitted += 1);
        *p.linked.borrow_mut() = Linked::default();
        let (mut linked, mut made) = <(Linked, Made)>::default();
        if let Err(why) = self.join(p, &mut linked, &mut made) {
            /* nothing has used what it made */
            made.destroy(&self.x.gpu);
            p.forget_link();
            self.x.stats(|t| t.programs_failed += 1);
            self.x.note(c"link", &format!("program {} failed to link: {}", p.name(), shortened(&why, 300)));
            p.say(why);
            return;
        }
        p.with(|p| {
            (p.linked, p.layout) = (true, made.layout);
            p.uniform_count = linked.uniforms.len() as u32;
            (p.uniform_blocks, p.loose_stages) = (Span::of(&linked.uniform_blocks), Span::of(&linked.loose_stages));
            (p.storage_blocks, p.units) = (Span::of(&linked.storage_blocks), Span::of(&linked.units));
            for (at, block) in linked.blocks.iter().enumerate() {
                let Some(block) = block else { continue };
                (p.loose[at], p.loose_bytes[at], p.loose_dirty[at]) = (block.0.as_ptr().cast(), block.0.len() as u32, Cell::new(true));
            }
        });
        /* the lists stay where they are: only the vectors move */
        (*p.linked.borrow_mut(), *p.made.borrow_mut()) = (linked, made);
        self.x.stats(|t| t.programs_linked += 1);
    }
    fn join(&self, p: &Program, l: &mut Linked, made: &mut Made) -> Result<(), String> {
        for s in p.attached.borrow().iter() {
            let m = s.module.borrow().clone().ok_or("an attached shader is not compiled")?;
            if l.stages[s.stage()].replace(m).is_some() {
                return Err("two shaders of one stage (multiple shader objects per stage are not used by the image)".into());
            }
        }
        let compute = l.stages[COMPUTE].is_some();
        if compute && l.stages[..COMPUTE].iter().any(Option::is_some) {
            return Err("compute and graphics stages in one program".into());
        }
        if !compute {
            if l.stages[VERTEX].is_none() {
                return Err("no vertex shader".into());
            }
            self.agree(p, l)?;
            l.join()?;
        }
        l.wants(self.x.v.can)?;
        p.with(|p| {
            p.compute = compute;
            for t in l.stages.iter().flatten().map(|m| &m.translation) {
                p.uses_bindless |= !t.bindless.is_empty();
                p.uses_draw_id |= t.uses_draw_id;
                p.writes_clip |= t.writes_clip_distance;
            }
            for input in l.stages[VERTEX].iter().flat_map(|m| &m.reflection.inputs) {
                let Some(first) = input.location else { continue };
                for at in (first..32).take(input.locations as usize) {
                    p.vertex_inputs |= 1 << at;
                    let at = at as usize;
                    (p.input_base[at], p.input_head[at], p.input_span[at]) = (input.base, first as u8, input.locations as u8);
                }
            }
        });
        l.number()?;
        let bytes = l.bind()?;
        p.with(|p| p.block_bytes = bytes);
        self.lay_out(p, l, made, if compute { vk::ShaderStageFlags::COMPUTE } else { vk::ShaderStageFlags::ALL_GRAPHICS })
    }
    /// FGO_SHADER_OPT: a rewrite of what one stage gives the next works only when both took it, and no other stage is there.
    /// A stage that took others is translated again with the common ones, and in the end with none.
    fn agree(&self, p: &Program, l: &mut Linked) -> Result<(), String> {
        let took = |l: &Linked, at: usize| l.stages[at].as_ref().map_or(0, |m| m.translation.interface & interface::BETWEEN_STAGES);
        let pair = l.stages[FRAGMENT].is_some() && l.stages[TESSELLATION_CONTROL..FRAGMENT].iter().all(Option::is_none);
        for round in 0.. {
            let first = took(l, VERTEX);
            let same = (TESSELLATION_CONTROL..=FRAGMENT).all(|at| l.stages[at].is_none() || took(l, at) == first);
            if same && (pair || first == 0) {
                break;
            }
            if round == 2 {
                return Err("stage-interface rewrites differ between the stages".into());
            }
            let common = if pair && round == 0 { first & took(l, FRAGMENT) } else { 0 };
            let rules = self.rules();
            let rules = Rules { interface: rules.interface & !interface::BETWEEN_STAGES | common, ..rules };
            for s in p.attached.borrow().iter().filter(|s| took(l, s.stage()) != common).collect::<Vec<_>>() {
                let m = s.translated(&rules);
                if !m.ok {
                    return Err(format!("a stage translated again without its interface rewrite failed: {}", m.log));
                }
                l.stages[s.stage()] = Some(Rc::new(m));
            }
        }
        let (took, count) = (took(l, VERTEX), self.all.rewritten.get() + 1);
        if took != 0 {
            self.all.rewritten.set(count);
            if count <= 3 || count % 25 == 0 {
                let name = p.name();
                let text = format!("vulkan executor: program {name} uses the stage-interface rewrites 0x{took:x} (FGO_SHADER_OPT; {count} programs so far)");
                self.x.gpu.log(1, &text);
            }
        }
        Ok(())
    }
    fn lay_out(&self, p: &Program, l: &Linked, made: &mut Made, stages: vk::ShaderStageFlags) -> Result<(), String> {
        let binding = |binding: u32, kind: vk::DescriptorType, count: u32| {
            vk::DescriptorSetLayoutBinding::default().binding(binding).descriptor_type(kind).descriptor_count(count).stage_flags(stages)
        };
        let uniforms = l.uniform_blocks.iter().copied().chain(l.loose_stages.iter().map(|st| LOOSE + st));
        let uniforms: Vec<_> = uniforms.map(|b| binding(b, vk::DescriptorType::UNIFORM_BUFFER_DYNAMIC, 1)).collect();
        let units: Vec<_> = l.units.iter().map(|u| binding(u.binding, descriptor(u.kind), u.count)).collect();
        let storage: Vec<_> = l.storage_blocks.iter().map(|b| binding(*b, vk::DescriptorType::STORAGE_BUFFER_DYNAMIC, 1)).collect();
        if uniforms.len() > self.x.v.most_uniform_blocks as usize {
            return Err("more uniform blocks than the device's dynamic uniform buffer limit".into());
        }
        if storage.len() > self.x.v.most_storage_blocks as usize {
            return Err("more storage blocks than the device's dynamic storage buffer limit".into());
        }
        let (bindless, empty) = self.x.fixed_layouts();
        let mut sets = [empty; SETS];
        for (at, bindings) in [(UNIFORMS, &uniforms), (UNITS, &units), (STORAGE, &storage)] {
            if !bindings.is_empty() {
                let info = vk::DescriptorSetLayoutCreateInfo::default().bindings(bindings);
                sets[at] = self.x.gpu.descriptor_set_layout(&info).map_err(|Failed| "descriptor set layout refused")?;
                made.sets.push(sets[at]);
            }
        }
        if p.with(|p| p.uses_bindless) {
            sets[BINDLESS] = bindless;
        }
        /* the draw's number, padded */
        let push = [vk::PushConstantRange { stage_flags: stages, offset: 0, size: 16 }];
        let info = vk::PipelineLayoutCreateInfo::default().set_layouts(&sets).push_constant_ranges(&push);
        made.layout = self.x.gpu.pipeline_layout(&info).map_err(|Failed| "pipeline layout refused")?;
        p.with(|p| (p.set_layouts, p.push_stages) = (sets, stages));
        Ok(())
    }

    /// A value for a location where nothing is, which OpenGL ignores.
    ///
    /// # Safety
    /// As `compile`.
    pub unsafe fn unknown_uniform(&self, p: *const ProgramState, location: i32) {
        // SAFETY: the caller's.
        let p = unsafe { Program::of(p) };
        self.x.note(c"uniform-loc", &format!("glUniform at location {location} not in program {} ({})", p.name(), p.sources()));
    }

    /* ---- pipelines */
    /// The stages' modules, made for the program's first pipeline: the game links hundreds of programs and draws with few.
    fn modules(&self, p: &Program) -> Option<[vk::ShaderModule; STAGES]> {
        for (at, m) in p.linked.borrow().stages.iter().enumerate() {
            let Some(m) = m else { continue };
            if p.made.borrow().modules[at] != vk::ShaderModule::null() {
                continue;
            }
            /* a device without them is never given 64-bit integers */
            if self.x.v.rules.lowers_int64() && !m.free_of_int64() {
                let text = format!("stage {at} of program {} still has 64-bit integers on a device without shaderInt64: refused", p.name());
                self.x.note(c"module", &text);
                return None;
            }
            let Ok(module) = self.module(&m.words) else {
                self.x.note(c"module", &format!("vkCreateShaderModule refused a stage of program {}", p.name()));
                return None;
            };
            p.made.borrow_mut().modules[at] = module;
        }
        Some(p.made.borrow().modules)
    }
    fn constant(&self, colors: u32) -> vk::ShaderModule {
        if let Some(module) = self.all.constant.borrow().get(&colors) {
            return *module;
        }
        let outputs: String = (0..colors).map(|k| format!("layout(location={k}) out vec4 o{k};\n")).collect();
        let writes: String = (0..colors).map(|k| format!("o{k}=vec4(0.5);")).collect();
        let words = glslang::owned(Stage::Fragment, &format!("#version 450\n{outputs}void main(){{{writes}}}\n"));
        let module = words.ok().and_then(|words| self.module(&words).ok()).unwrap_or_default();
        self.all.constant.borrow_mut().insert(colors, module);
        module
    }
    /// The vertex stage that makes floats of the inputs that are fetched as whole numbers.
    fn converting(&self, p: &Program, g: &Description) -> Option<vk::ShaderModule> {
        let masks = [g.unsigned, g.signed];
        if let Some(module) = p.made.borrow().converted.get(&masks) {
            return Some(*module);
        }
        let words = match &p.linked.borrow().stages[VERTEX] {
            Some(m) => m.with_whole_inputs(g.unsigned, g.signed),
            None => Err(String::new()),
        };
        let inputs = format!("(unsigned 0x{:x}, signed 0x{:x})", g.unsigned, g.signed);
        match words.and_then(|words| self.module(&words).map_err(|Failed| String::new())) {
            Ok(module) => {
                let said = self.all.converted.replace(self.all.converted.get() + 1);
                if said < 8 {
                    let name = p.name();
                    self.x.gpu.log(1, &format!("vulkan executor: program {name} vertex inputs fetched as integers and converted in the shader {inputs}"));
                }
                p.made.borrow_mut().converted.insert(masks, module);
                Some(module)
            }
            Err(log) => {
                self.x.note(c"vformat-convert", &format!("program {}: no vertex stage with integer-fetched inputs {inputs}: {log}", p.name()));
                None
            }
        }
    }
    /// Null: there is none; `Shared::refused` says that it is only this pipeline.
    ///
    /// # Safety
    /// As `compile`; `g`'s lists are there.
    pub unsafe fn pipeline(&self, p: *mut ProgramState, g: &Description) -> vk::Pipeline {
        // SAFETY: the caller's.
        let (p, key, bindings, attributes) = unsafe {
            (Program::of(p), list(g.key, g.key_bytes as usize), list(g.bindings, g.binding_count as usize), list(g.attributes, g.attribute_count as usize))
        };
        if let Some(pipeline) = p.made.borrow().pipelines.get(key) {
            if *pipeline == vk::Pipeline::null() {
                self.share(|s| s.refused = true);
            }
            return *pipeline;
        }
        let Some(mut modules) = self.modules(p) else { return vk::Pipeline::null() };
        if g.constant && modules[FRAGMENT] != vk::ShaderModule::null() {
            let constant = self.constant(g.color_count);
            if constant != vk::ShaderModule::null() {
                modules[FRAGMENT] = constant;
            }
        }
        if modules[VERTEX] != vk::ShaderModule::null() && g.unsigned | g.signed != 0 {
            let Some(module) = self.converting(p, g) else { return vk::Pipeline::null() };
            modules[VERTEX] = module;
        }
        let begun = Instant::now();
        let (first, retried, pipeline) = self.make(p, g, &modules, bindings, attributes);
        let took = begun.elapsed().as_secs_f64() * 1000.0;
        let (name, result) = (p.name(), retried.unwrap_or(first));
        if let Some(again) = retried {
            let text = format!("program {name}: VkResult {}, retried without the pipeline cache: {}", first.as_raw(), again.as_raw());
            self.x.note(c"pipeline", &text);
        }
        if result != vk::Result::SUCCESS {
            self.x.note(c"pipeline", &format!("graphics pipeline creation failed (program {name}, VkResult {})", result.as_raw()));
            self.write_down(p, g, bindings, attributes, result);
            /* a device that is lost or full stops everything; a refused pipeline only loses its draws */
            if !fatal(result) {
                p.made.borrow_mut().pipelines.insert(key.into(), vk::Pipeline::null());
                self.share(|s| s.refused = true);
            }
            return vk::Pipeline::null();
        }
        p.made.borrow_mut().pipelines.insert(key.into(), pipeline);
        self.share(|s| {
            s.pipelines += 1;
            s.pipeline_ms += took;
        });
        self.x.stats(|t| t.pipelines += 1);
        if took > 50.0 {
            self.x.note(c"slow-pipeline", &format!("a pipeline took {took:.1} ms to create (program {name})"));
        }
        pipeline
    }
    /// The driver's answer, the one without the pipeline cache if that was tried, and the pipeline.
    fn make(
        &self,
        p: &Program,
        g: &Description,
        modules: &[vk::ShaderModule; STAGES],
        bindings: &[vk::VertexInputBindingDescription],
        attributes: &[vk::VertexInputAttributeDescription],
    ) -> (vk::Result, Option<vk::Result>, vk::Pipeline) {
        use vk::DynamicState as D;
        let can = self.x.v.can;
        /* the clip planes that are on */
        let entry = [vk::SpecializationMapEntry { constant_id: 0, offset: 0, size: 4 }];
        let planes = g.clip_mask.to_ne_bytes();
        let planes = vk::SpecializationInfo::default().map_entries(&entry).data(&planes);
        let linked = p.linked.borrow();
        let stages = linked.stages[..COMPUTE].iter().enumerate().filter_map(|(at, m)| {
            let stage = vk::PipelineShaderStageCreateInfo::default().stage(EVERY[at].1).module(modules[at]).name(c"main");
            Some(if m.as_ref()?.translation.writes_clip_distance { stage.specialization_info(&planes) } else { stage })
        });
        let stages: Vec<_> = stages.collect();
        let vertices = vk::PipelineVertexInputStateCreateInfo::default().vertex_binding_descriptions(bindings).vertex_attribute_descriptions(attributes);
        let assembly = vk::PipelineInputAssemblyStateCreateInfo::default().topology(g.topology);
        let patches = vk::PipelineTessellationStateCreateInfo::default().patch_control_points(g.patch_points);
        let viewport = vk::PipelineViewportStateCreateInfo::default().viewport_count(1).scissor_count(1);
        let polygon = match g.polygon {
            0x1B01 => vk::PolygonMode::LINE,
            0x1B00 => vk::PolygonMode::POINT,
            _ => vk::PolygonMode::FILL,
        };
        let raster = vk::PipelineRasterizationStateCreateInfo::default();
        let raster = raster.depth_clamp_enable(g.depth_clamp && can & DEPTH_CLAMP != 0).polygon_mode(polygon).line_width(1.0);
        let samples = vk::PipelineMultisampleStateCreateInfo::default().rasterization_samples(vk::SampleCountFlags::TYPE_1);
        let samples = samples.alpha_to_coverage_enable(g.alpha_to_coverage);
        let depth = vk::PipelineDepthStencilStateCreateInfo::default().max_depth_bounds(1.0);
        let blend = g.blend.map(|b| {
            let e = b.equation();
            vk::PipelineColorBlendAttachmentState {
                blend_enable: b.enable.into(),
                src_color_blend_factor: e.src_color_blend_factor,
                dst_color_blend_factor: e.dst_color_blend_factor,
                color_blend_op: e.color_blend_op,
                src_alpha_blend_factor: e.src_alpha_blend_factor,
                dst_alpha_blend_factor: e.dst_alpha_blend_factor,
                alpha_blend_op: e.alpha_blend_op,
                color_write_mask: vk::ColorComponentFlags::from_raw(b.mask.into()),
            }
        });
        let colors = g.color_count.min(8) as usize;
        let blend = vk::PipelineColorBlendStateCreateInfo::default().attachments(&blend[..colors]);
        let mut dynamic = vec![
            D::VIEWPORT,
            D::SCISSOR,
            D::CULL_MODE,
            D::FRONT_FACE,
            D::PRIMITIVE_TOPOLOGY,
            D::DEPTH_TEST_ENABLE,
            D::DEPTH_WRITE_ENABLE,
            D::DEPTH_COMPARE_OP,
            D::STENCIL_TEST_ENABLE,
            D::STENCIL_OP,
            D::STENCIL_COMPARE_MASK,
            D::STENCIL_WRITE_MASK,
            D::STENCIL_REFERENCE,
            D::PRIMITIVE_RESTART_ENABLE,
            D::RASTERIZER_DISCARD_ENABLE,
            D::LINE_WIDTH,
            D::BLEND_CONSTANTS,
            D::DEPTH_BIAS_ENABLE,
        ];
        /* a dynamic stride has to be set before the draw: only for pipelines that read vertex buffers */
        if !bindings.is_empty() {
            dynamic.push(D::VERTEX_INPUT_BINDING_STRIDE);
        }
        if can & DEPTH_BOUNDS != 0 {
            dynamic.extend([D::DEPTH_BOUNDS, D::DEPTH_BOUNDS_TEST_ENABLE]);
        }
        if can & DYNAMIC_BLEND != 0 && colors != 0 {
            dynamic.extend([D::COLOR_BLEND_ENABLE_EXT, D::COLOR_BLEND_EQUATION_EXT, D::COLOR_WRITE_MASK_EXT]);
        }
        let dynamic = vk::PipelineDynamicStateCreateInfo::default().dynamic_states(&dynamic);
        let mut targets = vk::PipelineRenderingCreateInfo::default()
            .color_attachment_formats(&g.colors[..colors])
            .depth_attachment_format(g.depth)
            .stencil_attachment_format(g.stencil);
        let mut info = vk::GraphicsPipelineCreateInfo::default()
            .stages(&stages)
            .vertex_input_state(&vertices)
            .input_assembly_state(&assembly)
            .viewport_state(&viewport)
            .rasterization_state(&raster)
            .multisample_state(&samples)
            .depth_stencil_state(&depth)
            .color_blend_state(&blend)
            .dynamic_state(&dynamic)
            .layout(p.with(|p| p.layout))
            .push_next(&mut targets);
        if linked.stages[TESSELLATION_CONTROL].is_some() {
            info = info.tessellation_state(&patches);
        }
        if self.all.trace {
            /* the last line when the driver ends the process */
            self.x.gpu.log(0, &format!("vulkan executor: creating a pipeline for program {} ({})", p.name(), p.sources()));
        }
        let cache = self.share(|s| s.cache);
        let ask = |cache| self.x.gpu.graphics_pipeline_with(cache, &info);
        let (first, pipeline) = ask(cache);
        /* a cache entry the driver cannot use is one reason of a refusal on mobile drivers */
        if first == vk::Result::SUCCESS || fatal(first) || cache == vk::PipelineCache::null() {
            return (first, None, pipeline);
        }
        let (again, pipeline) = ask(vk::PipelineCache::null());
        (first, Some(again), pipeline)
    }
    /// # Safety
    /// As `compile`.
    pub unsafe fn compute_pipeline(&self, p: *mut ProgramState) -> vk::Pipeline {
        // SAFETY: the caller's.
        let p = unsafe { Program::of(p) };
        let there = p.made.borrow().compute;
        if there != vk::Pipeline::null() {
            return there;
        }
        let Some(modules) = self.modules(p) else { return vk::Pipeline::null() };
        let stage = vk::PipelineShaderStageCreateInfo::default().stage(vk::ShaderStageFlags::COMPUTE).module(modules[COMPUTE]).name(c"main");
        let info = vk::ComputePipelineCreateInfo::default().stage(stage).layout(p.with(|p| p.layout));
        let Ok(pipeline) = self.x.gpu.compute_pipeline_with(self.share(|s| s.cache), &info) else {
            self.x.note(c"compute-pipeline", &format!("compute pipeline creation failed (program {})", p.name()));
            return vk::Pipeline::null();
        };
        p.made.borrow_mut().compute = pipeline;
        self.x.stats(|t| t.pipelines += 1);
        pipeline
    }
    /// A driver that refuses a pipeline does not say why. What it was given goes to files beside the shader cache, once for
    /// each program, so that it can be tried again elsewhere: the game's GLSL, the translated one, the SPIR-V and the state.
    fn write_down(
        &self,
        p: &Program,
        g: &Description,
        bindings: &[vk::VertexInputBindingDescription],
        attributes: &[vk::VertexInputAttributeDescription],
        result: vk::Result,
    ) {
        let name = p.name();
        {
            let mut dumped = self.all.dumped.borrow_mut();
            if dumped.contains(&name) || dumped.len() >= 16 {
                return;
            }
            dumped.push(name);
        }
        let Some(cache) = env::var_os("FGO_SHADER_CACHE").filter(|v| !v.is_empty()) else { return };
        let mut place = cache;
        place.push("/../failed-pipelines");
        /* it may be there already; what cannot be written is only missing */
        _ = fs::create_dir(&place);
        place.push(format!("/program_{name}"));
        let write = |name: String, bytes: &[u8]| {
            let mut path = place.clone();
            path.push(name);
            _ = fs::write(path, bytes);
        };
        let mut state = format!(
            "program {name} VkResult {} topology {} patch_points {} colors {} depth {} stencil {} polygon 0x{:x} clip_mask 0x{:x} a2c {} depth_clamp {}\n",
            result.as_raw(),
            g.topology.as_raw(),
            g.patch_points,
            g.color_count,
            g.depth.as_raw(),
            g.stencil.as_raw(),
            g.polygon,
            g.clip_mask,
            bit(g.alpha_to_coverage),
            bit(g.depth_clamp),
        );
        let mut line = |text: fmt::Arguments| {
            state += &text.to_string();
            state.push('\n');
        };
        for (at, (format, blend)) in g.colors.iter().zip(&g.blend).enumerate().take(g.color_count as usize) {
            line(format_args!("color {at} format {} blend {} mask 0x{:x}", format.as_raw(), bit(blend.enable), blend.mask));
        }
        for b in bindings {
            line(format_args!("binding {} stride {} rate {}", b.binding, b.stride, b.input_rate.as_raw()));
        }
        for a in attributes {
            line(format_args!("attribute location {} binding {} format {} offset {}", a.location, a.binding, a.format.as_raw(), a.offset));
        }
        let linked = p.linked.borrow();
        let stages = || linked.stages.iter().zip(EVERY).filter_map(|(m, (_, _, stage))| Some((stage, m.as_ref()?)));
        for (stage, m) in stages() {
            let t = &m.translation;
            let does = [t.uses_draw_id, t.writes_clip_distance, t.uses_pointers, !t.bindless.is_empty()].map(bit);
            let words = m.words.len();
            line(format_args!("stage {stage} spirv_words {words} draw_id {} clip {} pointers {} bindless {}", does[0], does[1], does[2], does[3]));
        }
        write("_state.txt".into(), state.as_bytes());
        for s in p.attached.borrow().iter() {
            write(format!("_src_{:04x}.glsl", s.with(|s| s.kind)), &s.source.borrow());
        }
        for (stage, m) in stages() {
            write(format!("_{stage}.spv"), &m.words.iter().flat_map(|w| w.to_ne_bytes()).collect::<Vec<_>>());
            if !m.translation.text.is_empty() {
                write(format!("_{stage}_vulkan.glsl"), m.translation.text.as_bytes());
            }
        }
        let folder = place.to_string_lossy();
        self.x.note(c"pipeline", &format!("program {name}: sources, SPIR-V and pipeline state written to {folder}_*"));
    }

    /* ---- beginning and end */
    /// # Safety
    /// As `new`, for an executor without programs.
    pub unsafe fn init(v: &View) {
        // SAFETY: the caller's.
        unsafe { (*v.programs).programs = Some(Box::default()) }
    }
    /// What the GPU may still use goes when it is done with it.
    ///
    /// # Safety
    /// As `new`; also for an executor without programs.
    pub unsafe fn shutdown(v: &'a View) {
        // SAFETY: the caller's.
        let Some(all) = (unsafe { (*v.programs).programs.take() }) else { return };
        ahead::stop();
        let made: Vec<_> = all.programs.into_inner().into_values().map(|p| p.made.take()).collect();
        let constant = all.constant.into_inner();
        // SAFETY: the caller's.
        unsafe { Executor::new(v) }.gpu.defer(move |gpu| {
            made.into_iter().for_each(|m| m.destroy(gpu));
            constant.into_values().for_each(|m| gpu.destroy_shader(m));
        });
    }
}
fn fatal(r: vk::Result) -> bool {
    [vk::Result::ERROR_OUT_OF_HOST_MEMORY, vk::Result::ERROR_OUT_OF_DEVICE_MEMORY, vk::Result::ERROR_DEVICE_LOST].contains(&r)
}
