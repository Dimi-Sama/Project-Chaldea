//! The game's OpenGL commands that only change what later ones find: names, textures, samplers, shaders, uniforms, vertex
//! arrays, bindings and the fixed state (`vk_gl_state.cpp` is the C++ version). What draws, copies, waits or presents is
//! still in `vk_gl.cpp`, which reads the same [`State`].
//!
//! A command that OpenGL calls a mistake is recorded for `glGetError` and has no effect; one that is not known here is
//! refused, never guessed.
use super::{
    images::{Done, Executor, SamplerState, Texels, Texture, View},
    objects::{Guest, Objects},
    programs::{self, Blend, ProgramState, Programs, ShaderState, Work},
};
use crate::{Status, graphics::stream::Args};
use std::{
    env,
    ffi::{CStr, c_char},
    fs, ptr, slice,
};

pub const TEXTURE_UNITS: usize = 64;
const UNIFORM_BLOCKS: usize = 16;
const STORAGE_BLOCKS: usize = 16;
pub const ATTRIBUTES: usize = 16;
/// The last vertex binding is the executor's own.
const VERTEX_BINDINGS: u32 = 15;
pub const COLORS: usize = 8;

/* ---- what is shared with C++ (vk_gl.h) */
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ImageUnit {
    pub texture: u32,
    pub level: u32,
    pub layered: bool,
    pub layer: i32,
    pub access: u32,
    pub format: u32,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Indexed {
    pub buffer: u32,
    pub offset: u64,
    pub size: u64,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Range {
    pub address: u64,
    pub length: u64,
}
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
pub struct Attribute {
    pub enabled: bool,
    pub normalized: bool,
    pub integer: bool,
    pub longs: bool,
    pub size: u32,
    pub kind: u32,
    pub relative: u32,
    pub binding: u32,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct VertexBinding {
    pub buffer: u32,
    pub offset: u64,
    pub stride: u32,
    pub divisor: u32,
    pub address: u64,
    pub length: u64,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Stencil {
    pub compare: u32,
    pub reference: u32,
    pub mask: u32,
    pub fail: u32,
    pub depth_fail: u32,
    pub pass: u32,
    pub write: u32,
}
/// `State`.
#[repr(C)]
pub struct State {
    pub program: u32,
    pub draw_framebuffer: u32,
    pub read_framebuffer: u32,
    pub vertex_array: u32,
    pub array_buffer: u32,
    pub element_buffer: u32,
    pub indirect_buffer: u32,
    pub active_unit: u32,
    /// By unit, then by kind of texture (`slot`).
    pub textures: [[u32; 8]; TEXTURE_UNITS],
    pub samplers: [u32; TEXTURE_UNITS],
    pub images: [ImageUnit; 8],
    pub uniform_blocks: [Indexed; UNIFORM_BLOCKS],
    pub uniform_addresses: [Range; UNIFORM_BLOCKS],
    pub storage_blocks: [Indexed; STORAGE_BLOCKS],
    pub attributes: [Attribute; ATTRIBUTES],
    pub bindings: [VertexBinding; ATTRIBUTES],
    pub attributes_by_address: bool,
    pub elements_by_address: bool,
    pub uniforms_by_address: bool,
    pub elements: Range,

    pub depth_test: bool,
    pub depth_write: bool,
    pub cull: bool,
    pub scissor_test: bool,
    pub stencil_test: bool,
    pub restart_fixed: bool,
    pub restart: bool,
    pub discard: bool,
    pub alpha_to_coverage: bool,
    pub depth_clamp: bool,
    pub polygon_offset: bool,
    pub sample_shading: bool,
    pub depth_bounds_test: bool,
    pub clip_mask: u32,
    pub depth_compare: u32,
    pub cull_mode: u32,
    pub front_face: u32,
    pub polygon_mode: u32,
    pub blend: [Blend; COLORS],
    pub blend_color: [f32; 4],
    /// Front, back.
    pub stencil: [Stencil; 2],
    pub viewport: [i32; 4],
    pub scissor: [i32; 4],
    pub depth_range: [f32; 2],
    pub line_width: f32,
    pub clip_origin: u32,
    pub clip_depth: u32,
    pub clear_color: [f32; 4],
    pub clear_depth: f32,
    pub clear_stencil: i32,
    pub unpack_alignment: u32,
    pub unpack_row_length: u32,
    pub unpack_skip_rows: u32,
    pub unpack_skip_pixels: u32,
    pub unpack_image_height: u32,
    pub pack_alignment: u32,
    pub depth_bounds: [f32; 2],
}
const _: () = assert!(size_of::<State>() == 5008 && std::mem::offset_of!(State, stencil) == 4844);
/// `CallState`, the first part of `GLExec`.
#[repr(C)]
pub struct Shared {
    view: *const View,
    pub state: State,
    program: *mut ProgramState,
    program_name: u32,
    next_name: u32,
    error: u32,
}

/// # Safety
/// An executor with its view, on its thread.
pub unsafe fn view<'a>(e: *mut Shared) -> &'a View {
    // SAFETY: the caller's; the view lives as long as the executor.
    unsafe { &*(*e).view }
}
/// The game's mistake: OpenGL keeps the first one until the game asks.
///
/// # Safety
/// A live executor, on its thread.
pub unsafe fn failed(e: *mut Shared) {
    // SAFETY: the caller's.
    let error = unsafe { &mut (*e).error };
    if *error == 0 {
        *error = gl::INVALID_OPERATION;
    }
}

/* ---- the arguments, in the order of the call */
impl Args {
    pub fn u(&self, n: usize) -> u32 {
        self.i[n] as u32
    }
    pub fn int(&self, n: usize) -> i32 {
        self.i[n] as i32
    }
    fn on(&self, n: usize) -> bool {
        self.u(n) != 0
    }
    /// The first four are in the vector registers.
    pub fn float(&self, n: usize) -> f32 {
        f32::from_bits(if n < 4 { self.x[n] as u32 } else { self.i[n] as u32 })
    }
    fn double(&self, n: usize) -> f64 {
        f64::from_bits(if n < 4 { self.x[n] } else { self.i[n] })
    }
    pub fn at<T>(&self, n: usize) -> *mut T {
        ptr::with_exposed_provenance_mut(self.i[n] as usize)
    }
}
/// # Safety
/// The game's array has this element.
pub unsafe fn element<T: Copy>(list: *const T, n: usize) -> T {
    // SAFETY: the caller's.
    unsafe { list.add(n).read_unaligned() }
}
/// # Safety
/// Room for a value there.
unsafe fn give<T>(to: *mut T, v: T) {
    // SAFETY: the caller's.
    unsafe { to.write_unaligned(v) }
}

/// OpenGL's names that are only used here.
mod gl {
    pub use super::super::images::gl::*;
    pub const INVALID_OPERATION: u32 = 0x0502;
    pub const FRONT: u32 = 0x0404;
    pub const BACK: u32 = 0x0405;
    pub const FRONT_AND_BACK: u32 = 0x0408;
    pub const LOWER_LEFT: u32 = 0x8CA1;
    pub const FILL: u32 = 0x1B02;
    pub const TEXTURE0: u32 = 0x84C0;
    pub const TEXTURE_BUFFER: u32 = 0x8C2A;
    pub const ARRAY_BUFFER: u32 = 0x8892;
    pub const ELEMENT_ARRAY_BUFFER: u32 = 0x8893;
    pub const DRAW_INDIRECT_BUFFER: u32 = 0x8F3F;
    pub const UNIFORM_BUFFER: u32 = 0x8A11;
    pub const SHADER_STORAGE_BUFFER: u32 = 0x90D2;
}
/// The place of a kind of texture among those bound to a unit.
fn slot(target: u32) -> usize {
    match target {
        gl::TEXTURE_1D => 0,
        gl::TEXTURE_3D => 2,
        gl::TEXTURE_CUBE_MAP => 3,
        gl::TEXTURE_2D_ARRAY => 4,
        gl::TEXTURE_CUBE_MAP_ARRAY => 5,
        gl::TEXTURE_BUFFER => 6,
        gl::TEXTURE_1D_ARRAY | gl::TEXTURE_RECTANGLE => 7,
        _ => 1,
    }
}
fn mask(on: [bool; 4]) -> u8 {
    on.iter().enumerate().map(|(n, on)| u8::from(*on) << n).sum()
}

/// The game's value or values for a parameter.
#[derive(Clone, Copy)]
enum Given {
    Int(i32),
    Float(f32),
    /// Four for a border colour, else one.
    Floats(*const f32),
}
impl Given {
    /// # Safety
    /// `Floats` has at least one.
    unsafe fn float(self) -> f32 {
        match self {
            Self::Int(v) => v as f32,
            Self::Float(v) => v,
            // SAFETY: the caller's.
            Self::Floats(v) => unsafe { element(v, 0) },
        }
    }
    /// # Safety
    /// As `float`.
    unsafe fn whole(self) -> u32 {
        let Self::Int(v) = self else {
            // SAFETY: the caller's.
            let v = unsafe { self.float() };
            /* as the processor does it: too large is nothing */
            return if v.abs() < 9.2e18 { v as i64 as u32 } else { 0 };
        };
        v as u32
    }
}

/// The executor, for one command. Nothing of the shared part stays borrowed across a note or a mistake, which C++ writes
/// down there.
pub struct Calls<'a> {
    e: *mut Shared,
    pub v: &'a View,
}
impl<'a> Calls<'a> {
    /// # Safety
    /// A live executor, on its thread.
    pub unsafe fn new(e: *mut Shared) -> Self {
        // SAFETY: the caller's; the view lives as long as the executor.
        unsafe { Self { e, v: &*(*e).view } }
    }
    /// One change, or a copy of what is wanted. `f` calls nothing that comes back here.
    pub fn with<T>(&self, f: impl FnOnce(&mut Shared) -> T) -> T {
        // SAFETY: `new`'s, on one thread.
        f(unsafe { &mut *self.e })
    }
    fn set<T>(&self, f: impl FnOnce(&mut State) -> T) -> Done {
        self.with(|e| f(&mut e.state));
        Ok(())
    }
    fn images(&self) -> Executor<'a> {
        // SAFETY: `new`'s.
        unsafe { Executor::new(self.v) }
    }
    pub fn guest(&self) -> Guest<'a> {
        // SAFETY: `new`'s, after `init`.
        unsafe { Guest::new(self.v) }
    }
    pub fn work(&self) -> Work<'a> {
        // SAFETY: as above.
        unsafe { Work::new(self.v) }
    }
    pub fn objects(&self) -> &'a Objects {
        // SAFETY: as above.
        unsafe { Objects::of(self.v) }
    }
    pub fn programs(&self) -> &'a Programs {
        // SAFETY: as above.
        unsafe { Programs::of(self.v) }
    }
    fn note(&self, reason: &CStr, text: &str) {
        self.images().note(reason, text);
    }
    fn mistake(&self, what: &CStr) -> Done {
        self.images().mistake(what)
    }
    fn refuse(&self, reason: &CStr, text: &str) -> Done {
        self.note(reason, text);
        Err(Status::Unavailable)
    }
    fn new_name(&self) -> u32 {
        self.with(|e| {
            let name = e.next_name;
            e.next_name = name.wrapping_add(1);
            name
        })
    }
    /// # Safety
    /// Here and below: what the game gave with the command is there, as OpenGL says.
    pub unsafe fn new_names(&self, count: i32, out: *mut u32, what: &CStr, make: impl Fn(u32)) -> Done {
        if count < 0 || out.is_null() {
            return self.mistake(what);
        }
        for n in 0..count as usize {
            let name = self.new_name();
            make(name);
            // SAFETY: the caller's.
            unsafe { give(out.add(n), name) };
        }
        Ok(())
    }
    /// `change` gets each unit from `first` on, and its new name.
    unsafe fn units(&self, a: &Args, mut change: impl FnMut(usize, u32) -> Option<()>) -> Option<()> {
        let (first, count, names) = (a.u(0), a.int(1), a.at::<u32>(2));
        for n in 0..count.max(0) as u32 {
            let unit = first.wrapping_add(n) as usize;
            if unit >= TEXTURE_UNITS {
                break;
            }
            // SAFETY: the caller's.
            change(unit, if names.is_null() { 0 } else { unsafe { element(names, n as usize) } })?;
        }
        Some(())
    }

    /* ---- textures and samplers */
    fn texture(&self, name: u32) -> Option<&'a mut Texture> {
        // SAFETY: the texture's own place, and no two of these are used at once.
        unsafe { self.objects().address(name).as_mut() }
    }
    unsafe fn upload(&self, a: &Args, deep: bool, compressed: bool) -> Done {
        let t = self.objects().address(a.u(0));
        if t.is_null() {
            return self.mistake(c"upload to an unknown texture");
        }
        /* name, level, x, y (, z), width, height (, depth), then the format */
        let (z, size) = if deep { (a.int(4), 5) } else { (0, 4) };
        let depth = if deep { a.u(7) } else { 1 };
        let rest = if deep { 8 } else { 6 };
        let (format, second) = (a.u(rest), a.u(rest + 1));
        let (kind, bytes) = if compressed { (0, second.into()) } else { (second, 0) };
        let texels = self.with(|e| {
            let s = &e.state;
            Texels {
                level: a.u(1),
                at: [a.int(2), a.int(3), z],
                size: [a.u(size), a.u(size + 1), depth],
                format,
                kind,
                compressed: compressed.into(),
                pixels: a.at(rest + 2),
                compressed_bytes: bytes,
                alignment: s.unpack_alignment,
                row_length: s.unpack_row_length,
                skip_rows: s.unpack_skip_rows,
                skip_pixels: s.unpack_skip_pixels,
                image_height: s.unpack_image_height,
                zero: 0,
            }
        });
        // SAFETY: the caller's.
        unsafe { self.images().upload(t, &texels) }
    }
    unsafe fn texture_parameter(&self, a: &Args, value: Given) -> Done {
        let t = self.objects().address(a.u(0));
        if t.is_null() || matches!(value, Given::Floats(v) if v.is_null()) {
            return self.mistake(c"parameter of an unknown texture");
        }
        // SAFETY: a texture that lives; its sampler part is in it. The caller's for the values.
        unsafe { self.parameter(t, &raw mut (*t).sampler, a.u(1), value) };
        Ok(())
    }
    unsafe fn sampler_parameter(&self, a: &Args, value: Given) -> Done {
        let s = self.objects().sampler(a.u(0));
        if s.is_null() || matches!(value, Given::Floats(v) if v.is_null()) {
            return self.mistake(c"parameter of an unknown sampler");
        }
        // SAFETY: a sampler that lives. The caller's for the values.
        unsafe { self.parameter(ptr::null_mut(), s, a.u(1), value) };
        Ok(())
    }
    /// `t`: null for a sampler, which has only the parameters of `s`.
    unsafe fn parameter(&self, t: *mut Texture, s: *mut SamplerState, name: u32, value: Given) {
        let guest = self.guest();
        guest.changed();
        // SAFETY: the caller's.
        let (whole, float) = unsafe { (value.whole(), value.float()) };
        let sampler = |change: &dyn Fn(&mut SamplerState)| {
            // SAFETY: the caller's, and nothing else uses it now.
            change(unsafe { &mut *s });
        };
        let texture = |change: &dyn Fn(&mut Texture)| {
            if !t.is_null() {
                // SAFETY: as above.
                change(unsafe { &mut *t });
                // SAFETY: as above.
                unsafe { guest.forget_view(t) };
            }
        };
        match name {
            0x2801 => sampler(&|s| s.min_filter = whole),
            0x2800 => sampler(&|s| s.mag_filter = whole),
            0x2802 => sampler(&|s| s.wrap[0] = whole),
            0x2803 => sampler(&|s| s.wrap[1] = whole),
            0x8072 => sampler(&|s| s.wrap[2] = whole),
            0x813A => sampler(&|s| s.min_lod = float),
            0x813B => sampler(&|s| s.max_lod = float),
            0x8501 => sampler(&|s| s.lod_bias = float),
            0x84FE => sampler(&|s| s.max_anisotropy = float),
            0x884C => sampler(&|s| s.compare_mode = whole),
            0x884D => sampler(&|s| s.compare = whole),
            0x1004 if let Given::Floats(v) = value => {
                // SAFETY: the caller's: four for this one.
                let color = [0, 1, 2, 3].map(|n| unsafe { element(v, n) });
                sampler(&|s| s.border = color);
            }
            0x813C => texture(&|t| t.base_level = whole),
            0x813D => texture(&|t| t.max_level = whole),
            0x8E42..=0x8E45 => texture(&|t| t.swizzle[name as usize - 0x8E42] = whole),
            0x90EA => texture(&|t| t.depth_or_stencil = whole),
            _ => self.note(c"tex-param", &format!("texture/sampler parameter 0x{name:x} ignored")),
        }
    }

    /* ---- shaders and programs */
    unsafe fn source(&self, a: &Args) -> Done {
        let s = self.programs().shader(a.u(0));
        if s.is_null() {
            return self.mistake(c"source of an unknown shader");
        }
        let (count, texts, lengths) = (a.int(1), a.at::<*const c_char>(2), a.at::<i32>(3));
        let mut source = Vec::new();
        for n in 0..count.max(0) as usize {
            if texts.is_null() {
                break;
            }
            // SAFETY: the caller's; a text without a length ends with a zero.
            unsafe {
                let text = element(texts, n);
                if text.is_null() {
                    continue;
                }
                let length = if lengths.is_null() { -1 } else { element(lengths, n) };
                source.extend_from_slice(match usize::try_from(length) {
                    Ok(length) => slice::from_raw_parts(text.cast(), length),
                    Err(_) => CStr::from_ptr(text).to_bytes(),
                });
            }
        }
        /* diagnostics (FGO_SHADER_REPLACE_DIR): <dir>/<type>_<fnv1a>.glsl is used in place of the game's source of that name */
        if let Some(mut path) = env::var_os("FGO_SHADER_REPLACE_DIR") {
            let hash = source.iter().fold(0xcbf2_9ce4_8422_2325, |h: u64, b| (h ^ u64::from(*b)).wrapping_mul(0x0100_0000_01b3));
            // SAFETY: a shader that lives.
            path.push(format!("/{:04x}_{hash:016x}.glsl", unsafe { (*s).kind }));
            if let Ok(other) = fs::read(&path) {
                self.note(c"shader-replaced", &format!("shader source {} replaced (diagnostics)", path.to_string_lossy()));
                source = other;
            }
        }
        // SAFETY: as above.
        unsafe { programs::set_source(s, &source) };
        Ok(())
    }
    /// `find` answers for a shader or program that is there.
    unsafe fn value<T>(&self, a: &Args, of: *const T, missing: &CStr, unknown: &CStr, find: impl FnOnce(&T, u32) -> Option<i32>) -> Done {
        let out = a.at::<i32>(2);
        // SAFETY: one that lives, or null.
        let (Some(of), false) = (unsafe { of.as_ref() }, out.is_null()) else { return self.mistake(missing) };
        let Some(v) = find(of, a.u(1)) else { return self.mistake(unknown) };
        // SAFETY: the caller's.
        unsafe { give(out, v) };
        Ok(())
    }
    /// As much of it as there is room for, with a zero.
    unsafe fn text<T>(&self, a: &Args, of: *const T, missing: &CStr, find: impl FnOnce(&T) -> &[u8]) -> Done {
        // SAFETY: one that lives, or null.
        let Some(of) = (unsafe { of.as_ref() }) else { return self.mistake(missing) };
        let (text, room, length, out) = (find(of), a.int(1), a.at::<i32>(2), a.at::<u8>(3));
        let mut count = 0;
        if !out.is_null() && room > 0 {
            count = text.len().min(room as usize - 1);
            // SAFETY: the caller's: this much room.
            unsafe {
                ptr::copy_nonoverlapping(text.as_ptr(), out, count);
                out.add(count).write(0);
            }
        }
        if !length.is_null() {
            // SAFETY: the caller's.
            unsafe { give(length, count as i32) };
        }
        Ok(())
    }
    /// A program for more than a question about it: one left for later is linked now.
    pub fn ready(&self, name: u32) -> *mut ProgramState {
        let p = self.programs().program(name);
        if !p.is_null() && self.programs().waiting() {
            // SAFETY: it lives.
            unsafe { self.work().settle(p) }
        }
        p
    }
    /// The program in use, or null.
    pub fn current(&self) -> *mut ProgramState {
        let (program, name, wanted) = self.with(|e| (e.program, e.program_name, e.state.program));
        if !program.is_null() && name == wanted {
            return program;
        }
        let program = self.ready(wanted);
        self.with(|e| (e.program, e.program_name) = (program, wanted));
        program
    }
    /// For each program there is.
    pub fn each_program(&self, f: impl FnMut(*mut ProgramState)) {
        let mut all = vec![ptr::null_mut(); self.programs().list(&mut [])];
        self.programs().list(&mut all);
        all.into_iter().for_each(f);
    }
    /// The one in use is looked up again: `name` is about to be deleted, or without one, all are.
    pub fn forget_program(&self, name: Option<u32>) {
        self.with(|e| {
            if name.is_none_or(|name| name == e.program_name) {
                (e.program, e.program_name) = (ptr::null_mut(), 0);
            }
        });
    }
    /// No program is in use, if it was this one.
    pub fn unuse(&self, name: u32) {
        self.with(|e| {
            if e.state.program == name {
                e.state.program = 0;
            }
        });
    }
    unsafe fn uniform(&self, name: &str, location: i32, count: i32, (components, base): (u32, u32), data: *const u8) -> Done {
        let program = self.current();
        let wrong = |what: &str| {
            let text = std::ffi::CString::new(format!("{name}{what}")).unwrap_or_default();
            self.mistake(&text)
        };
        if program.is_null() {
            return wrong(" without a program");
        }
        let Ok(count) = u32::try_from(count) else { return wrong(" count") };
        if let Ok(at) = u32::try_from(location)
            && !data.is_null()
        {
            // SAFETY: a program that lives, and the caller's.
            unsafe {
                if !programs::set_uniform(program, at, count, components, base, data) {
                    self.work().unknown_uniform(program, location);
                }
            }
        }
        Ok(())
    }

    /* ---- vertex arrays and buffers */
    /// The game only uses the vertex array 0.
    fn array(&self, name: u32) -> Done {
        if name == 0 { Ok(()) } else { self.refuse(c"vao", &format!("vertex array object {name} (the image uses object 0)")) }
    }
    fn attribute(&self, at: u32, most: u32, change: impl FnOnce(&mut Attribute)) -> Done {
        if at >= most {
            return self.mistake(c"attribute index");
        }
        self.set(|s| change(&mut s.attributes[at as usize]))
    }
    fn vertex_binding(&self, at: u32, buffer: u32, offset: u64, stride: u32) -> Done {
        if at >= VERTEX_BINDINGS {
            return self.mistake(c"vertex binding index");
        }
        self.set(|s| {
            let b = &mut s.bindings[at as usize];
            (b.buffer, b.offset, b.stride) = (buffer, offset, stride);
        })
    }
    fn attribute_binding(&self, at: u32, binding: u32) -> Done {
        if at >= ATTRIBUTES as u32 || binding >= VERTEX_BINDINGS {
            return self.mistake(c"attribute binding");
        }
        self.set(|s| s.attributes[at as usize].binding = binding)
    }
    /// An attribute with a binding of its own, from the buffer that is bound.
    fn pointer(&self, at: u32, format: Attribute, offset: u64, stride: u32) -> Done {
        if at >= VERTEX_BINDINGS {
            return self.mistake(c"attribute index");
        }
        let none = self.with(|Shared { state: s, .. }| {
            let a = &mut s.attributes[at as usize];
            *a = Attribute { enabled: a.enabled, longs: a.longs, ..format };
            let b = &mut s.bindings[at as usize];
            (b.buffer, b.offset, b.stride) = (s.array_buffer, offset, stride);
            b.buffer == 0
        });
        if none { self.mistake(c"client-memory vertex arrays are not used by the image") } else { Ok(()) }
    }
    fn client_state(&self, what: u32, on: bool) -> Done {
        match what {
            0x8F1E => return self.set(|s| s.attributes_by_address = on),
            0x8F1F => return self.set(|s| s.elements_by_address = on),
            0x936E => return self.set(|s| s.uniforms_by_address = on),
            0x8F40 if on => self.note(c"indirect-unified", "DRAW_INDIRECT_UNIFIED_NV"),
            0x8F40 => {}
            _ => self.note(c"client-state", &format!("client state 0x{what:x}")),
        }
        Ok(())
    }
    fn address_range(&self, a: &Args) -> Done {
        let (what, at, range) = (a.u(0), a.u(1), Range { address: a.i[2], length: a.i[3] });
        match what {
            0x8F20 if at >= VERTEX_BINDINGS => return self.mistake(c"vertex address index"),
            0x8F20 => self.set(|s| {
                let b = &mut s.bindings[at as usize];
                (b.address, b.length) = (range.address, range.length);
            })?,
            0x8F29 => self.set(|s| s.elements = range)?,
            0x936F if at >= UNIFORM_BLOCKS as u32 => return self.mistake(c"uniform address index"),
            0x936F => self.set(|s| s.uniform_addresses[at as usize] = range)?,
            _ => return self.refuse(c"address-range", &format!("address range pname 0x{what:x}")),
        }
        self.images().stats(|s| *(if range.address != 0 { &mut s.ranges_bound } else { &mut s.ranges_cleared }) += 1);
        Ok(())
    }
    fn block(&self, a: &Args, [offset, size]: [u64; 2], reason: &CStr) -> Done {
        let (target, at, new) = (a.u(0), a.u(1) as usize, Indexed { buffer: a.u(2), offset, size });
        match target {
            gl::UNIFORM_BUFFER if at >= UNIFORM_BLOCKS => self.mistake(c"uniform binding index"),
            gl::UNIFORM_BUFFER => self.set(|s| s.uniform_blocks[at] = new),
            gl::SHADER_STORAGE_BUFFER if at >= STORAGE_BLOCKS => self.mistake(c"storage binding index"),
            gl::SHADER_STORAGE_BUFFER => self.set(|s| s.storage_blocks[at] = new),
            _ => self.refuse(reason, &format!("indexed buffer target 0x{target:x}")),
        }
    }

    /* ---- the fixed state */
    /// `color`: one of the colour outputs, or all.
    fn enable(&self, what: u32, on: bool, color: Option<i32>) -> Done {
        match what {
            0x0BE2 => {
                return self.set(|s| match color {
                    Some(n) if n >= 0 => s.blend.iter_mut().skip(n as usize).take(1).for_each(|b| b.enable = on),
                    _ => s.blend.iter_mut().for_each(|b| b.enable = on),
                });
            }
            0x0B71 => return self.set(|s| s.depth_test = on),
            0x0B44 => return self.set(|s| s.cull = on),
            0x0C11 => return self.set(|s| s.scissor_test = on),
            0x0B90 => return self.set(|s| s.stencil_test = on),
            0x8D69 => return self.set(|s| s.restart_fixed = on),
            0x8C89 => return self.set(|s| s.discard = on),
            0x809E => return self.set(|s| s.alpha_to_coverage = on),
            0x864F => return self.set(|s| s.depth_clamp = on),
            0x8890 => return self.set(|s| s.depth_bounds_test = on),
            0x3000..0x3008 => {
                let bit = 1 << (what - 0x3000);
                return self.set(|s| s.clip_mask = if on { s.clip_mask | bit } else { s.clip_mask & !bit });
            }
            0x8F9D => {
                self.set(|s| s.restart = on)?;
                if on {
                    self.note(c"restart", "GL_PRIMITIVE_RESTART (index assumed the type's maximum)");
                }
            }
            /* dithering is the implementation's choice; one sample per pixel; cubes are always seamless; the point size is the
            shader's; debug output */
            0x0BD0 | 0x809D | 0x884F | 0x8642 | 0x92E0 | 0x8242 => {}
            0x8037 if on => return self.refuse(c"polygon-offset", "GL_POLYGON_OFFSET_FILL"),
            0x8DB9 if on => return self.refuse(c"fb-srgb", "GL_FRAMEBUFFER_SRGB"),
            0x8C36 | 0x0B20 | 0x0B41 if on => self.note(c"cap", &format!("capability 0x{what:x} enabled")),
            0x8037 | 0x8DB9 | 0x8C36 | 0x0B20 | 0x0B41 => {}
            _ => return self.refuse(c"cap", &format!("capability 0x{what:x}")),
        }
        Ok(())
    }
    fn blend(&self, change: impl Fn(&mut Blend)) -> Done {
        self.set(|s| s.blend.iter_mut().for_each(change))
    }
    fn stencil(&self, face: u32, change: impl Fn(&mut Stencil)) -> Done {
        self.set(|s| {
            for (n, one) in [gl::FRONT, gl::BACK].into_iter().enumerate() {
                if face == one || face == gl::FRONT_AND_BACK {
                    change(&mut s.stencil[n]);
                }
            }
        })
    }
    fn pixel_store(&self, what: u32, v: i32) -> Done {
        let known = self.with(|e| {
            let s = &mut e.state;
            let (to, v) = match what {
                0x0CF5 => (&mut s.unpack_alignment, v.max(1)),
                0x0CF2 => (&mut s.unpack_row_length, v),
                0x0CF3 => (&mut s.unpack_skip_rows, v),
                0x0CF4 => (&mut s.unpack_skip_pixels, v),
                0x806E => (&mut s.unpack_image_height, v),
                0x0D05 => (&mut s.pack_alignment, v),
                _ => return false,
            };
            *to = v as u32;
            true
        });
        if !known {
            self.note(c"pixel-store", &format!("pixel store 0x{what:x}"));
        }
        Ok(())
    }
}
/// Bytes of one component of an attribute.
fn component(kind: u32) -> u32 {
    match kind {
        gl::FLOAT | gl::INT | gl::UNSIGNED_INT => 4,
        gl::SHORT | gl::UNSIGNED_SHORT | gl::HALF_FLOAT => 2,
        _ => 1,
    }
}

/// `Handler` of `vk_gl.h`; the first argument is the `GLExec`.
pub type Handler = unsafe extern "C" fn(*mut Shared, &Args, &mut u64) -> Status;
/// Commands by name: what each does with the call, its arguments and its answer. `$host` is what C++ has the address of.
macro_rules! commands {
    ($host:ident: $($($name:ident)|+ = |$c:ident, $a:ident, $r:ident| $do:expr;)*) => {
        /// The command of this name, if it is one of these.
        pub fn command(name: &str) -> Option<Handler> {
            match name {
                $($(stringify!($name))|+ => {
                    /// # Safety
                    /// What the game gave with the command is there.
                    #[allow(unused_unsafe)]
                    unsafe fn run($c: &Calls, $a: &Args, $r: &mut u64) -> Done {
                        // SAFETY: the caller's.
                        unsafe { $do }
                    }
                    /// # Safety
                    /// As `run`, with a live executor, on its thread.
                    unsafe extern "C" fn command(e: *mut $host, a: &Args, r: &mut u64) -> Status {
                        // SAFETY: the caller's.
                        unsafe { run(&Calls::new(e), a, r) }.into()
                    }
                    Some(command)
                })*
                _ => None,
            }
        }
    };
}
pub(super) use commands;
/// A list the game gives, which may be missing.
///
/// # Safety
/// It is there when it is not null.
unsafe fn names<'a>(a: &Args) -> impl Iterator<Item = u32> + use<'a> {
    let (count, list) = (a.int(0), a.at::<u32>(1));
    // SAFETY: the caller's.
    (0..if list.is_null() { 0 } else { count.max(0) as usize }).map(move |n| unsafe { element(list, n) })
}
/// The type of a uniform's values (`BaseType`).
const FLOAT: u32 = 0;
const INT: u32 = 1;
const UINT: u32 = 2;

commands! { Shared:
    /* textures */
    glGenTextures = |c, a, _r| c.new_names(a.int(0), a.at(1), c"glGenTextures arguments", |name| c.objects().create(name, 0));
    glCreateTextures = |c, a, _r| {
        let (count, out) = (a.int(1), a.at::<u32>(2));
        if count >= 0 && !out.is_null() {
            c.images().stats(|s| s.textures += count as u64);
        }
        c.new_names(count, out, c"glCreateTextures arguments", |name| c.objects().create(name, a.u(0)))
    };
    glDeleteTextures = |c, a, _r| {
        for name in names(a) {
            if c.guest().delete(name) {
                c.set(|s| s.textures.iter_mut().flatten().filter(|t| **t == name).for_each(|t| *t = 0))?;
            }
        }
        Ok(())
    };
    glIsTexture = |c, a, r| {
        *r = (!c.objects().address(a.u(0)).is_null()).into();
        Ok(())
    };
    glTextureSubImage2D = |c, a, _r| c.upload(a, false, false);
    glTextureSubImage3D = |c, a, _r| c.upload(a, true, false);
    glCompressedTextureSubImage2D = |c, a, _r| c.upload(a, false, true);
    glCompressedTextureSubImage3D = |c, a, _r| c.upload(a, true, true);
    glTextureParameteri = |c, a, _r| c.texture_parameter(a, Given::Int(a.int(2)));
    glTextureParameterf = |c, a, _r| c.texture_parameter(a, Given::Float(a.float(2)));
    glTextureParameterfv = |c, a, _r| c.texture_parameter(a, Given::Floats(a.at(2)));
    glTextureView = |c, a, _r| c.guest().show(a.u(0), a.u(1), a.u(2), a.u(3), [a.u(4), a.u(5)], [a.u(6), a.u(7)]);
    glTextureBuffer = |c, a, _r| {
        /* one with an image stays what it is */
        let Some(t) = c.texture(a.u(0)).filter(|t| !t.allocated) else { return c.mistake(c"glTextureBuffer texture") };
        if t.target == 0 {
            t.target = gl::TEXTURE_BUFFER;
        }
        (t.internal, t.buffer, t.buffer_offset, t.buffer_size, t.allocated) = (a.u(1), a.u(2), 0, 0, false);
        let guest = c.guest();
        guest.changed();
        guest.drop_texels(t);
        Ok(())
    };
    glGetTextureSamplerHandleNV | glGetTextureSamplerHandleARB = |c, a, r| {
        *r = c.guest().handle(a.u(0), a.u(1));
        if *r == 0 {
            c.note(c"handle", &format!("no handle for texture {} sampler {}", a.u(0), a.u(1)));
        }
        Ok(())
    };
    glGetTextureHandleNV | glGetTextureHandleARB = |c, a, r| {
        *r = c.guest().handle(a.u(0), 0);
        Ok(())
    };
    glMakeTextureHandleResidentNV | glMakeTextureHandleResidentARB = |c, a, _r| c.guest().set_resident(a.i[0], true);
    glMakeTextureHandleNonResidentNV | glMakeTextureHandleNonResidentARB = |c, a, _r| c.guest().set_resident(a.i[0], false);
    glIsTextureHandleResidentNV | glIsTextureHandleResidentARB = |c, a, r| {
        *r = (a.i[0] != 0 && c.objects().handle(a.i[0]).is_some_and(|h| h.resident)).into();
        Ok(())
    };

    /* samplers and units */
    glGenSamplers = |c, a, _r| c.new_names(a.int(0), a.at(1), c"glGenSamplers arguments", |name| c.objects().create_sampler(name));
    glDeleteSamplers = |c, a, _r| {
        for name in names(a) {
            if c.guest().delete_sampler(name) {
                c.set(|s| s.samplers.iter_mut().filter(|s| **s == name).for_each(|s| *s = 0))?;
            }
        }
        Ok(())
    };
    glIsSampler = |c, a, r| {
        *r = (!c.objects().sampler(a.u(0)).is_null()).into();
        Ok(())
    };
    glSamplerParameteri = |c, a, _r| c.sampler_parameter(a, Given::Int(a.int(2)));
    glSamplerParameterf = |c, a, _r| c.sampler_parameter(a, Given::Float(a.float(2)));
    glSamplerParameterfv = |c, a, _r| c.sampler_parameter(a, Given::Floats(a.at(2)));
    glBindSampler = |c, a, _r| {
        let unit = a.u(0) as usize;
        if unit < TEXTURE_UNITS { c.set(|s| s.samplers[unit] = a.u(1)) } else { c.mistake(c"sampler unit out of range") }
    };
    glBindSamplers = |c, a, _r| {
        c.units(a, |unit, name| c.set(|s| s.samplers[unit] = name).ok());
        Ok(())
    };
    glActiveTexture = |c, a, _r| c.set(|s| s.active_unit = a.u(0).wrapping_sub(gl::TEXTURE0));
    glBindMultiTextureEXT = |c, a, _r| {
        let (unit, target, name) = (a.u(0).wrapping_sub(gl::TEXTURE0) as usize, a.u(1), a.u(2));
        if unit >= TEXTURE_UNITS {
            return c.mistake(c"texture unit out of range");
        }
        if name != 0 {
            let Some(t) = c.texture(name) else { return c.mistake(c"binding of an unknown texture") };
            if t.target == 0 {
                t.target = target;
            }
        }
        c.set(|s| s.textures[unit][slot(target)] = name)
    };
    glBindTextures = |c, a, _r| {
        let all = c.units(a, |unit, name| {
            if name == 0 {
                return c.set(|s| s.textures[unit] = [0; 8]).ok();
            }
            let target = c.texture(name).map(|t| t.target).filter(|t| *t != 0)?;
            c.set(|s| s.textures[unit][slot(target)] = name).ok()
        });
        if all.is_some() { Ok(()) } else { c.mistake(c"glBindTextures with an unknown texture") }
    };
    glBindImageTexture = |c, a, _r| {
        let new = ImageUnit { texture: a.u(1), level: a.u(2), layered: a.on(3), layer: a.int(4), access: a.u(5), format: a.u(6) };
        if a.u(0) < 8 { c.set(|s| s.images[a.u(0) as usize] = new) } else { c.mistake(c"image unit out of range") }
    };

    /* shaders and programs */
    glCreateShader = |c, a, r| {
        let name = c.new_name();
        c.programs().create_shader(name, a.u(0));
        *r = name.into();
        Ok(())
    };
    glShaderSource = |c, a, _r| c.source(a);
    glCompileShader = |c, a, _r| {
        let s = c.programs().shader(a.u(0));
        if s.is_null() {
            return c.mistake(c"compile of an unknown shader");
        }
        c.work().compile(s);
        Ok(())
    };
    glGetShaderiv = |c, a, _r| {
        let s = c.programs().shader(a.u(0));
        if !s.is_null() && a.u(1) == 0x8B84 {
            c.work().finish_shader(s); /* the length of its log is only known then */
        }
        c.value(a, s, c"glGetShaderiv", c"glGetShaderiv pname", ShaderState::value)
    };
    glGetShaderInfoLog = |c, a, _r| c.text(a, c.programs().shader(a.u(0)), c"glGetShaderInfoLog", |s| s.log.list());
    glGetShaderSource = |c, a, _r| c.text(a, c.programs().shader(a.u(0)), c"glGetShaderSource", |s| s.source.list());
    /* the programs it is attached to keep it */
    glDeleteShader = |c, a, _r| {
        c.programs().delete_shader(a.u(0));
        Ok(())
    };
    glIsShader = |c, a, r| {
        *r = (!c.programs().shader(a.u(0)).is_null()).into();
        Ok(())
    };
    glCreateProgram = |c, _a, r| {
        let name = c.new_name();
        c.programs().create(name);
        *r = name.into();
        Ok(())
    };
    glAttachShader = |c, a, _r| {
        let p = c.ready(a.u(0));
        if p.is_null() || c.programs().shader(a.u(1)).is_null() {
            return c.mistake(c"glAttachShader objects");
        }
        if c.programs().attach(p, a.u(1)) { Ok(()) } else { c.mistake(c"shader attached twice") }
    };
    glDetachShader = |c, a, _r| {
        let p = c.ready(a.u(0));
        if p.is_null() {
            return c.mistake(c"glDetachShader program");
        }
        programs::detach(p, a.u(1));
        Ok(())
    };
    glValidateProgram = |c, a, _r| {
        let Some(p) = c.programs().program(a.u(0)).as_mut() else { return c.mistake(c"validate of an unknown program") };
        p.validated = p.linked;
        Ok(())
    };
    /* whether it is linked and valid (0x8B82, 0x8B83) is known before it is */
    glGetProgramiv = |c, a, _r| c.value(a, if matches!(a.u(1), 0x8B82 | 0x8B83) { c.programs().program(a.u(0)) } else { c.ready(a.u(0)) }, c"glGetProgramiv", c"glGetProgramiv pname", ProgramState::value);
    glGetProgramInfoLog = |c, a, _r| c.text(a, c.ready(a.u(0)), c"glGetProgramInfoLog", |p| p.log.list());
    glUseProgram = |c, a, _r| {
        let (name, mut program) = (a.u(0), ptr::null_mut());
        if name != 0 {
            program = c.ready(name);
            if program.is_null() {
                return c.mistake(c"use of an unknown program");
            }
        }
        c.with(|e| (e.program, e.program_name, e.state.program) = (program, name, name));
        Ok(())
    };
    glIsProgram = |c, a, r| {
        *r = (!c.programs().program(a.u(0)).is_null()).into();
        Ok(())
    };
    glGetUniformLocation = |c, a, r| {
        let (p, name) = (c.ready(a.u(0)), a.at::<c_char>(1));
        let there = p.as_ref().is_some_and(|p| p.linked) && !name.is_null();
        let location = if there { programs::uniform_location(p, &CStr::from_ptr(name).to_string_lossy()) } else { -1 };
        *r = i64::from(location) as u64;
        Ok(())
    };
    glUniform1fv = |c, a, _r| c.uniform("glUniform1fv", a.int(0), a.int(1), (1, FLOAT), a.at(2));
    glUniform1iv = |c, a, _r| c.uniform("glUniform1iv", a.int(0), a.int(1), (1, INT), a.at(2));
    glUniform1uiv = |c, a, _r| c.uniform("glUniform1uiv", a.int(0), a.int(1), (1, UINT), a.at(2));
    glUniform2fv = |c, a, _r| c.uniform("glUniform2fv", a.int(0), a.int(1), (2, FLOAT), a.at(2));
    glUniform2iv = |c, a, _r| c.uniform("glUniform2iv", a.int(0), a.int(1), (2, INT), a.at(2));
    glUniform2uiv = |c, a, _r| c.uniform("glUniform2uiv", a.int(0), a.int(1), (2, UINT), a.at(2));
    glUniform3fv = |c, a, _r| c.uniform("glUniform3fv", a.int(0), a.int(1), (3, FLOAT), a.at(2));
    glUniform3iv = |c, a, _r| c.uniform("glUniform3iv", a.int(0), a.int(1), (3, INT), a.at(2));
    glUniform3uiv = |c, a, _r| c.uniform("glUniform3uiv", a.int(0), a.int(1), (3, UINT), a.at(2));
    glUniform4fv = |c, a, _r| c.uniform("glUniform4fv", a.int(0), a.int(1), (4, FLOAT), a.at(2));
    glUniform4iv = |c, a, _r| c.uniform("glUniform4iv", a.int(0), a.int(1), (4, INT), a.at(2));
    glUniform4uiv = |c, a, _r| c.uniform("glUniform4uiv", a.int(0), a.int(1), (4, UINT), a.at(2));
    glUniform1f = |c, a, _r| c.uniform("glUniform1f", a.int(0), 1, (1, FLOAT), [1].map(|n| a.float(n)).as_ptr().cast());
    glUniform1i = |c, a, _r| c.uniform("glUniform1i", a.int(0), 1, (1, INT), [1].map(|n| a.u(n)).as_ptr().cast());
    glUniform1ui = |c, a, _r| c.uniform("glUniform1ui", a.int(0), 1, (1, UINT), [1].map(|n| a.u(n)).as_ptr().cast());
    glUniform2f = |c, a, _r| c.uniform("glUniform2f", a.int(0), 1, (2, FLOAT), [1, 2].map(|n| a.float(n)).as_ptr().cast());
    glUniform2i = |c, a, _r| c.uniform("glUniform2i", a.int(0), 1, (2, INT), [1, 2].map(|n| a.u(n)).as_ptr().cast());
    glUniform2ui = |c, a, _r| c.uniform("glUniform2ui", a.int(0), 1, (2, UINT), [1, 2].map(|n| a.u(n)).as_ptr().cast());
    glUniform3f = |c, a, _r| c.uniform("glUniform3f", a.int(0), 1, (3, FLOAT), [1, 2, 3].map(|n| a.float(n)).as_ptr().cast());
    glUniform3i = |c, a, _r| c.uniform("glUniform3i", a.int(0), 1, (3, INT), [1, 2, 3].map(|n| a.u(n)).as_ptr().cast());
    glUniform3ui = |c, a, _r| c.uniform("glUniform3ui", a.int(0), 1, (3, UINT), [1, 2, 3].map(|n| a.u(n)).as_ptr().cast());
    glUniform4f = |c, a, _r| c.uniform("glUniform4f", a.int(0), 1, (4, FLOAT), [1, 2, 3, 4].map(|n| a.float(n)).as_ptr().cast());
    glUniform4i = |c, a, _r| c.uniform("glUniform4i", a.int(0), 1, (4, INT), [1, 2, 3, 4].map(|n| a.u(n)).as_ptr().cast());
    glUniform4ui = |c, a, _r| c.uniform("glUniform4ui", a.int(0), 1, (4, UINT), [1, 2, 3, 4].map(|n| a.u(n)).as_ptr().cast());

    /* vertex arrays and buffers */
    glBindVertexArray = |c, a, _r| {
        if a.on(0) {
            return c.mistake(c"glBindVertexArray of a non-zero object (no vertex array objects are created)");
        }
        c.set(|s| s.vertex_array = 0)
    };
    glVertexArrayAttribFormat = |c, a, _r| {
        c.array(a.u(0)).and_then(|()| {
            c.attribute(a.u(1), ATTRIBUTES as u32, |at| {
                *at = Attribute { size: a.u(2), kind: a.u(3), normalized: a.on(4), relative: a.u(5), integer: false, longs: false, ..*at };
            })
        })
    };
    glVertexAttribFormat = |c, a, _r| {
        c.attribute(a.u(0), ATTRIBUTES as u32, |at| {
            *at = Attribute { size: a.u(1), kind: a.u(2), normalized: a.on(3), relative: a.u(4), integer: false, ..*at };
        })
    };
    glVertexArrayAttribBinding = |c, a, _r| c.array(a.u(0)).and_then(|()| c.attribute_binding(a.u(1), a.u(2)));
    glVertexAttribBinding = |c, a, _r| c.attribute_binding(a.u(0), a.u(1));
    glVertexArrayVertexBuffer = |c, a, _r| c.array(a.u(0)).and_then(|()| c.vertex_binding(a.u(1), a.u(2), a.i[3], a.u(4)));
    glBindVertexBuffer = |c, a, _r| c.vertex_binding(a.u(0), a.u(1), a.i[2], a.u(3));
    glEnableVertexArrayAttrib = |c, a, _r| c.array(a.u(0)).and_then(|()| c.attribute(a.u(1), ATTRIBUTES as u32, |at| at.enabled = true));
    glDisableVertexArrayAttrib = |c, a, _r| c.array(a.u(0)).and_then(|()| c.attribute(a.u(1), ATTRIBUTES as u32, |at| at.enabled = false));
    glVertexAttribPointer = |c, a, _r| {
        let (size, kind) = (a.u(1), a.u(2));
        let format = Attribute { enabled: false, normalized: a.on(3), integer: false, longs: false, size, kind, relative: 0, binding: a.u(0) };
        c.pointer(a.u(0), format, a.i[5], if a.on(4) { a.u(4) } else { size.wrapping_mul(component(kind)) })
    };
    glVertexAttribIPointer = |c, a, _r| {
        let format = Attribute { enabled: false, normalized: false, integer: true, longs: false, size: a.u(1), kind: a.u(2), relative: 0, binding: a.u(0) };
        c.pointer(a.u(0), format, a.i[4], a.u(3))
    };
    glVertexAttribFormatNV = |c, a, _r| {
        let at = a.u(0);
        if at >= VERTEX_BINDINGS {
            return c.mistake(c"attribute index");
        }
        c.set(|s| {
            let to = &mut s.attributes[at as usize];
            *to = Attribute { size: a.u(1), kind: a.u(2), normalized: a.on(3), integer: false, relative: 0, binding: at, ..*to };
            s.bindings[at as usize].stride = a.u(4);
        })
    };
    glEnableVertexArrayEXT = |c, a, _r| c.array(a.u(0)).and_then(|()| c.client_state(a.u(1), true));
    glDisableVertexArrayEXT = |c, a, _r| c.array(a.u(0)).and_then(|()| c.client_state(a.u(1), false));
    glEnableClientState = |c, a, _r| c.client_state(a.u(0), true);
    glDisableClientState = |c, a, _r| c.client_state(a.u(0), false);
    glBufferAddressRangeNV = |c, a, _r| c.address_range(a);
    glBindBufferRange = |c, a, _r| c.block(a, [a.i[3], a.i[4]], c"bind-range");
    glBindBufferBase = |c, a, _r| c.block(a, [0, 0], c"bind-base");
    glBindBuffer = |c, a, _r| {
        c.set(|s| match a.u(0) {
            gl::ARRAY_BUFFER => s.array_buffer = a.u(1),
            gl::ELEMENT_ARRAY_BUFFER => s.element_buffer = a.u(1),
            gl::DRAW_INDIRECT_BUFFER => s.indirect_buffer = a.u(1),
            _ => {}
        })
    };

    /* the fixed state */
    glEnable = |c, a, _r| c.enable(a.u(0), true, None);
    glDisable = |c, a, _r| c.enable(a.u(0), false, None);
    glEnablei = |c, a, _r| c.enable(a.u(0), true, Some(a.int(1)));
    glDisablei = |c, a, _r| c.enable(a.u(0), false, Some(a.int(1)));
    glViewport = |c, a, _r| c.set(|s| s.viewport = [0, 1, 2, 3].map(|n| a.int(n)));
    glScissor = |c, a, _r| c.set(|s| s.scissor = [0, 1, 2, 3].map(|n| a.int(n)));
    glDepthFunc = |c, a, _r| c.set(|s| s.depth_compare = a.u(0));
    glDepthMask = |c, a, _r| c.set(|s| s.depth_write = a.on(0));
    glColorMask = |c, a, _r| c.blend(|b| b.mask = mask([0, 1, 2, 3].map(|n| a.on(n))));
    glColorMaski = |c, a, _r| {
        let at = a.u(0) as usize;
        if at < COLORS { c.set(|s| s.blend[at].mask = mask([1, 2, 3, 4].map(|n| a.on(n)))) } else { c.mistake(c"glColorMaski index") }
    };
    glBlendFuncSeparate = |c, a, _r| c.blend(|b| (b.source, b.target, b.source_alpha, b.target_alpha) = (a.u(0), a.u(1), a.u(2), a.u(3)));
    glBlendEquation = |c, a, _r| c.blend(|b| (b.equation, b.equation_alpha) = (a.u(0), a.u(0)));
    glBlendEquationSeparate = |c, a, _r| c.blend(|b| (b.equation, b.equation_alpha) = (a.u(0), a.u(1)));
    glStencilFunc = |c, a, _r| c.stencil(gl::FRONT_AND_BACK, |s| (s.compare, s.reference, s.mask) = (a.u(0), a.u(1), a.u(2)));
    glStencilFuncSeparate = |c, a, _r| c.stencil(a.u(0), |s| (s.compare, s.reference, s.mask) = (a.u(1), a.u(2), a.u(3)));
    glStencilOp = |c, a, _r| c.stencil(gl::FRONT_AND_BACK, |s| (s.fail, s.depth_fail, s.pass) = (a.u(0), a.u(1), a.u(2)));
    glStencilOpSeparate = |c, a, _r| c.stencil(a.u(0), |s| (s.fail, s.depth_fail, s.pass) = (a.u(1), a.u(2), a.u(3)));
    glStencilMaskSeparate = |c, a, _r| c.stencil(a.u(0), |s| s.write = a.u(1));
    glCullFace = |c, a, _r| c.set(|s| s.cull_mode = a.u(0));
    glFrontFace = |c, a, _r| c.set(|s| s.front_face = a.u(0));
    glPolygonMode = |c, a, _r| {
        let mode = a.u(1);
        if mode != gl::FILL && c.v.can & programs::POLYGON_LINES == 0 {
            return c.refuse(c"polygon-mode", &format!("polygon mode 0x{mode:x} without fillModeNonSolid"));
        }
        c.set(|s| s.polygon_mode = mode)
    };
    glLineWidth = |c, a, _r| c.set(|s| s.line_width = a.float(0));
    glClipControl = |c, a, _r| {
        c.set(|s| (s.clip_origin, s.clip_depth) = (a.u(0), a.u(1)))?;
        if a.u(0) == gl::LOWER_LEFT { Ok(()) } else { c.refuse(c"clip-origin", "GL_UPPER_LEFT clip origin") }
    };
    glPixelStorei = |c, a, _r| c.pixel_store(a.u(0), a.int(1));
    glDepthBoundsEXT = |c, a, _r| c.set(|s| s.depth_bounds = [a.double(0) as f32, a.double(1) as f32]);
    glClearColor = |c, a, _r| c.set(|s| s.clear_color = [0, 1, 2, 3].map(|n| a.float(n)));
    glClearDepthf = |c, a, _r| c.set(|s| s.clear_depth = a.float(0));
    glClearStencil = |c, a, _r| c.set(|s| s.clear_stencil = a.int(0));
    glPointParameterf | glPointParameteri | glPointParameterfv | glPointParameteriv = |c, a, _r| {
        c.note(c"point-param", &format!("point parameter 0x{:x}", a.u(0)));
        Ok(())
    };
    glGetError = |c, _a, r| {
        *r = c.with(|e| std::mem::take(&mut e.error)).into();
        Ok(())
    };
    /* they change nothing of the picture */
    glPushDebugGroup | glPopDebugGroup = |_c, _a, _r| Ok(());
}
