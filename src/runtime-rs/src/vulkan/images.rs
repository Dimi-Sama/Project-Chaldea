//! A texture's image, the pixels the game gives it, its views, and samplers (`vk_gl_images.cpp` is the C++ version).
//!
//! Every image lives in the GENERAL layout. Pixels become the image's own texels by OpenGL's conversion rules, exactly;
//! a combination the game does not use is refused, never guessed.
use super::{
    gpu::{Allocation, Failed, Gpu, call},
    submit::refused,
};
use crate::{Status, shaders::ffi::CRules};
use ash::vk::{self, AccessFlags2 as Access, Format as F, FormatFeatureFlags as Can, ImageUsageFlags as Usage, PipelineStageFlags2 as Stage};
use std::{ffi::c_void, ptr, slice};

pub type Done<T = ()> = Result<T, Status>;

/// OpenGL's names.
pub mod gl {
    pub const TEXTURE_1D: u32 = 0x0DE0;
    pub const TEXTURE_2D: u32 = 0x0DE1;
    pub const TEXTURE_3D: u32 = 0x806F;
    pub const TEXTURE_RECTANGLE: u32 = 0x84F5;
    pub const TEXTURE_CUBE_MAP: u32 = 0x8513;
    pub const TEXTURE_1D_ARRAY: u32 = 0x8C18;
    pub const TEXTURE_2D_ARRAY: u32 = 0x8C1A;
    pub const TEXTURE_CUBE_MAP_ARRAY: u32 = 0x9009;

    pub const STENCIL_INDEX: u32 = 0x1901;
    pub const DEPTH_COMPONENT: u32 = 0x1902;
    pub const RED: u32 = 0x1903;
    pub const GREEN: u32 = 0x1904;
    pub const BLUE: u32 = 0x1905;
    pub const ALPHA: u32 = 0x1906;
    pub const RGB: u32 = 0x1907;
    pub const RGBA: u32 = 0x1908;
    pub const BGR: u32 = 0x80E0;
    pub const BGRA: u32 = 0x80E1;
    pub const RG: u32 = 0x8227;
    pub const RG_INTEGER: u32 = 0x8228;
    pub const RED_INTEGER: u32 = 0x8D94;
    pub const RGBA_INTEGER: u32 = 0x8D99;

    pub const BYTE: u32 = 0x1400;
    pub const UNSIGNED_BYTE: u32 = 0x1401;
    pub const SHORT: u32 = 0x1402;
    pub const UNSIGNED_SHORT: u32 = 0x1403;
    pub const INT: u32 = 0x1404;
    pub const UNSIGNED_INT: u32 = 0x1405;
    pub const FLOAT: u32 = 0x1406;
    pub const HALF_FLOAT: u32 = 0x140B;
    pub const UNSIGNED_SHORT_4_4_4_4: u32 = 0x8033;
    pub const UNSIGNED_SHORT_4_4_4_4_REV: u32 = 0x8365;
    pub const UNSIGNED_INT_8_8_8_8_REV: u32 = 0x8367;
    pub const UNSIGNED_INT_2_10_10_10_REV: u32 = 0x8368;
    pub const UNSIGNED_INT_10F_11F_11F_REV: u32 = 0x8C3B;

    pub const NEAREST: u32 = 0x2600;
    pub const LINEAR: u32 = 0x2601;
    pub const NEAREST_MIPMAP_NEAREST: u32 = 0x2700;
    pub const NEAREST_MIPMAP_LINEAR: u32 = 0x2702;
    pub const LINEAR_MIPMAP_LINEAR: u32 = 0x2703;
    pub const REPEAT: u32 = 0x2901;
    pub const CLAMP_TO_BORDER: u32 = 0x812D;
    pub const CLAMP_TO_EDGE: u32 = 0x812F;
    pub const MIRRORED_REPEAT: u32 = 0x8370;
    pub const MIRROR_CLAMP_TO_EDGE: u32 = 0x8743;
    pub const COMPARE_REF_TO_TEXTURE: u32 = 0x884E;
    /// The first of the eight comparisons, in Vulkan's order.
    pub const NEVER: u32 = 0x0200;
    pub const LEQUAL: u32 = 0x0203;
}

/* ---- what is shared with C++ */
/// `SamplerState` of `vk_gl.h`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SamplerState {
    pub min_filter: u32,
    pub mag_filter: u32,
    pub wrap: [u32; 3],
    pub min_lod: f32,
    pub max_lod: f32,
    pub lod_bias: f32,
    pub max_anisotropy: f32,
    pub border: [f32; 4],
    pub compare_mode: u32,
    pub compare: u32,
}
impl Default for SamplerState {
    fn default() -> Self {
        Self {
            min_filter: gl::NEAREST_MIPMAP_LINEAR,
            mag_filter: gl::LINEAR,
            wrap: [gl::REPEAT; 3],
            min_lod: -1000.0,
            max_lod: 1000.0,
            lod_bias: 0.0,
            max_anisotropy: 1.0,
            border: [0.0; 4],
            compare_mode: 0,
            compare: gl::LEQUAL,
        }
    }
}
impl SamplerState {
    /// Bit for bit.
    pub fn same(&self, other: &Self) -> bool {
        // SAFETY: fifteen 32-bit values without holes.
        let words = |s: &Self| unsafe { std::mem::transmute::<Self, [u32; 15]>(*s) };
        words(self) == words(other)
    }
    /// Whole numbers have no filter.
    pub fn unfiltered(&self) -> Self {
        let levels = ![gl::NEAREST, gl::LINEAR].contains(&self.min_filter);
        let min_filter = if levels { gl::NEAREST_MIPMAP_NEAREST } else { gl::NEAREST };
        Self { min_filter, mag_filter: gl::NEAREST, max_anisotropy: 1.0, ..*self }
    }
}
/// `Texture` of `vk_gl.h`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Texture {
    pub name: u32,
    pub target: u32,
    pub allocated: bool,
    pub image: vk::Image,
    pub memory: Allocation,
    pub format: vk::Format,
    pub internal: u32,
    pub width: u32,
    pub height: u32,
    pub depth: u32,
    pub layers: u32,
    pub levels: u32,
    pub aspect: vk::ImageAspectFlags,
    pub depth_format: bool,
    pub stencil_format: bool,
    pub compressed: bool,
    /// The game's 4 bits per channel, kept as 8.
    pub rgba4: bool,
    pub view: vk::ImageView,
    pub view_type: vk::ImageViewType,
    /// Of a texture view, in its parent's image.
    pub first_level: u32,
    pub first_layer: u32,
    pub buffer: u32,
    pub buffer_offset: u64,
    pub buffer_size: u64,
    pub buffer_view: vk::BufferView,
    pub buffer_generation: u64,
    pub sampler: SamplerState,
    pub base_level: u32,
    pub max_level: u32,
    pub swizzle: [u32; 4],
    /// Which half of a depth and stencil image the shaders read.
    pub depth_or_stencil: u32,
    pub generation: u64,
    /// Of a texture view: the texture that has the image.
    pub root: *mut Texture,
}
const _: () = assert!(size_of::<Texture>() == 264 && size_of::<SamplerState>() == 60);
/// What a view needs to know of the image it shows.
#[derive(Clone, Copy)]
pub struct Shown {
    pub image: vk::Image,
    /// Plain colours: neither compressed nor depth nor stencil.
    plain: bool,
    compressed: bool,
}
/// A new image, and what was asked for.
pub struct Stored {
    image: vk::Image,
    memory: Allocation,
    kind: Kind,
    internal: u32,
    size: [u32; 3],
    layers: u32,
    levels: u32,
}
impl Texture {
    pub fn new(name: u32, target: u32) -> Self {
        Self {
            name,
            target,
            allocated: false,
            image: vk::Image::null(),
            memory: Allocation::default(),
            format: F::UNDEFINED,
            internal: 0,
            width: 0,
            height: 0,
            depth: 1,
            layers: 1,
            levels: 1,
            aspect: vk::ImageAspectFlags::empty(),
            depth_format: false,
            stencil_format: false,
            compressed: false,
            rgba4: false,
            view: vk::ImageView::null(),
            view_type: vk::ImageViewType::TYPE_2D,
            first_level: 0,
            first_layer: 0,
            buffer: 0,
            buffer_offset: 0,
            buffer_size: 0,
            buffer_view: vk::BufferView::null(),
            buffer_generation: 0,
            sampler: SamplerState::default(),
            base_level: 0,
            max_level: 1000,
            swizzle: [gl::RED, gl::GREEN, gl::BLUE, gl::ALPHA],
            depth_or_stencil: gl::DEPTH_COMPONENT,
            generation: 0,
            root: ptr::null_mut(),
        }
    }
    fn is(&mut self, kind: Kind, internal: u32) {
        (self.allocated, self.format, self.internal) = (true, kind.format, internal);
        (self.depth_format, self.stencil_format, self.compressed) = (kind.depth, kind.stencil, kind.compressed);
        self.aspect = kind.aspect();
        self.generation += 1;
    }
    /// It has an image now.
    pub fn has(&mut self, new: Stored) {
        self.is(new.kind, new.internal);
        (self.image, self.memory, self.rgba4) = (new.image, new.memory, new.internal == RGBA4);
        ([self.width, self.height, self.depth], self.layers, self.levels) = (new.size, new.layers, new.levels);
        self.view_type = view_type(self.target);
    }
    /// It is a view now, of the texture with the image, given with its address. Levels and layers: the first of the image, and how many.
    pub fn shows(&mut self, (address, root): (*mut Self, &Self), target: u32, internal: u32, kind: Kind, levels: [u32; 2], layers: [u32; 2]) {
        self.is(kind, internal);
        (self.root, self.image, self.target) = (address, root.image, target);
        ([self.first_level, self.levels], [self.first_layer, self.layers]) = (levels, layers);
        /* the size of its own level 0 */
        let size = |of: u32| of.checked_shr(levels[0]).unwrap_or(0).max(1);
        (self.width, self.height, self.depth) = (size(root.width), size(root.height), root.depth);
        self.view_type = match target {
            gl::TEXTURE_1D | gl::TEXTURE_1D_ARRAY => vk::ImageViewType::TYPE_2D,
            _ => view_type(target),
        };
    }
    pub fn shown(&self) -> Shown {
        Shown { image: self.image, plain: !self.compressed && !self.depth_format && !self.stencil_format, compressed: self.compressed }
    }
    pub fn aspect(&self) -> vk::ImageAspectFlags {
        self.aspect
    }
    /// The shaders read whole numbers from it.
    pub fn reads_whole(&self) -> bool {
        integer(self.format) || self.depth_or_stencil == gl::STENCIL_INDEX && self.stencil_format
    }
    /// The GPU is done with its own image.
    pub fn free_image(mut self, gpu: &Gpu) {
        if self.image != vk::Image::null() {
            gpu.destroy_image(self.image);
            gpu.free(&mut self.memory);
        }
    }
}
/// The beginning of `fgo_stream_stats`.
#[repr(C)]
pub struct Stats {
    pub calls: u64,
    pub unavailable: u64,
    pub errors: u64,
    pub draws: u64,
    pub presents: u64,
    pub stages_submitted: u64,
    pub stages_compiled: u64,
    pub stages_failed: u64,
    pub programs_submitted: u64,
    pub programs_linked: u64,
    pub programs_failed: u64,
    pub textures: u64,
    samplers: u64,
    pub targets: u64,
    pub ranges_bound: u64,
    pub ranges_cleared: u64,
    images: u64,
    image_views: u64,
    uploads: u64,
    upload_bytes: u64,
    pub image_copies: u64,
    image_barriers: u64,
    depth_targets: u64,
    pub translations: u64,
    pub pipelines: u64,
}
/// `fgo_vk_gl` of `vk_gl_rust.cpp`: the executor, for one call.
#[repr(C)]
pub struct View {
    pub gpu: *const super::gpu::View,
    pub executor: *mut c_void,
    pub physical: vk::PhysicalDevice,
    pub stats: *mut Stats,
    pub most_lod_bias: f32,
    pub most_anisotropy: f32,
    pub shared: *mut super::objects::Shared,
    pub border_colors: u32,
    pub most_texels: u32,
    /// Descriptors not in use may change while others of their set are.
    pub update_unused: u32,
    /// What the device can (`programs`).
    pub can: u32,
    pub programs: *mut super::programs::Shared,
    pub rules: CRules,
    pub most_uniform_blocks: u32,
    pub most_storage_blocks: u32,
    pub drawing: *mut super::draws::Shared,
    pub hooks: *const super::watch::Hooks,
    /// The portable device, which has the game's buffers.
    pub device: *mut crate::graphics::Device,
    pub ring: *mut super::ring::Ring,
    /// Goes up when a buffer is released.
    pub buffer_epoch: *const u64,
    /// The serial last submitted.
    pub submitted: *const u64,
    /// `FGO_VK_CALL_TIMING`: of the draws' stages.
    pub stage_ticks: *mut [u64; 6],
    /// What offsets in a uniform or a storage buffer are multiples of.
    pub uniform_align: u64,
    pub storage_align: u64,
    pub most_uniform_range: u32,
    pub zero: u32,
    pub passing: *mut super::passes::Shared,
    pub watching: *mut super::watch::Shared,
    pub frame: *mut super::frame::Shared,
    pub host: *const super::frame::Host,
}
/// `fgo_vk_texels`: an upload, with the game's rules for its rows.
#[repr(C)]
pub struct Texels {
    pub level: u32,
    pub at: [i32; 3],
    pub size: [u32; 3],
    pub format: u32,
    pub kind: u32,
    pub compressed: u32,
    pub pixels: *const u8,
    pub compressed_bytes: u64,
    pub alignment: u32,
    pub row_length: u32,
    pub skip_rows: u32,
    pub skip_pixels: u32,
    pub image_height: u32,
    pub zero: u32,
}
/// `fgo_vk_part`: what a view shows of an image.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub struct Part {
    pub level: u32,
    pub levels: u32,
    pub layer: u32,
    pub layers: u32,
    pub kind: vk::ImageViewType,
    pub aspect: vk::ImageAspectFlags,
    pub format: vk::Format,
}

impl Part {
    /// Counted from the image's first level and layer instead of the texture's.
    pub fn within(&mut self, t: &Texture) {
        self.level += t.first_level;
        self.layer += t.first_layer;
    }
}

/* ---- formats */
/// What an OpenGL internal format is here.
#[derive(Clone, Copy)]
pub struct Kind {
    pub format: vk::Format,
    pub depth: bool,
    pub stencil: bool,
    pub compressed: bool,
}
#[rustfmt::skip]
const COLORS: [(u32, F); 34] = [
    (0x8058, F::R8G8B8A8_UNORM), (0x8C43, F::R8G8B8A8_SRGB), (RGBA4, F::R8G8B8A8_UNORM), (0x8059, F::A2B10G10R10_UNORM_PACK32),
    (0x8229, F::R8_UNORM), (0x822A, F::R16_UNORM), (0x822B, F::R8G8_UNORM), (0x822C, F::R16G16_UNORM),
    (0x822D, F::R16_SFLOAT), (0x822E, F::R32_SFLOAT), (0x822F, F::R16G16_SFLOAT), (0x8230, F::R32G32_SFLOAT),
    (0x8231, F::R8_SINT), (0x8232, F::R8_UINT), (0x8233, F::R16_SINT), (0x8234, F::R16_UINT), (0x8235, F::R32_SINT), (0x8236, F::R32_UINT),
    (0x8237, F::R8G8_SINT), (0x8238, F::R8G8_UINT), (0x8239, F::R16G16_SINT), (0x823A, F::R16G16_UINT), (0x823B, F::R32G32_SINT), (0x823C, F::R32G32_UINT),
    (0x8814, F::R32G32B32A32_SFLOAT), (0x881A, F::R16G16B16A16_SFLOAT), (0x8C3A, F::B10G11R11_UFLOAT_PACK32),
    (0x8D70, F::R32G32B32A32_UINT), (0x8D82, F::R32G32B32A32_SINT), (0x8D76, F::R16G16B16A16_UINT), (0x8D88, F::R16G16B16A16_SINT),
    (0x8D7C, F::R8G8B8A8_UINT), (0x8D8E, F::R8G8B8A8_SINT), (0x805B, F::R16G16B16A16_UNORM),
];
pub const RGBA4: u32 = 0x8056;
#[rustfmt::skip]
const BLOCKS: [(u32, F); 16] = [
    (0x83F0, F::BC1_RGB_UNORM_BLOCK), (0x83F1, F::BC1_RGBA_UNORM_BLOCK), (0x83F2, F::BC2_UNORM_BLOCK), (0x83F3, F::BC3_UNORM_BLOCK),
    (0x8C4C, F::BC1_RGB_SRGB_BLOCK), (0x8C4D, F::BC1_RGBA_SRGB_BLOCK), (0x8C4E, F::BC2_SRGB_BLOCK), (0x8C4F, F::BC3_SRGB_BLOCK),
    (0x8DBB, F::BC4_UNORM_BLOCK), (0x8DBC, F::BC4_SNORM_BLOCK), (0x8DBD, F::BC5_UNORM_BLOCK), (0x8DBE, F::BC5_SNORM_BLOCK),
    (0x8E8C, F::BC7_UNORM_BLOCK), (0x8E8D, F::BC7_SRGB_BLOCK), (0x8E8E, F::BC6H_SFLOAT_BLOCK), (0x8E8F, F::BC6H_UFLOAT_BLOCK),
];
impl Kind {
    fn aspect(&self) -> vk::ImageAspectFlags {
        use vk::ImageAspectFlags as Aspect;
        match (self.depth, self.stencil) {
            (true, true) => Aspect::DEPTH | Aspect::STENCIL,
            (true, false) => Aspect::DEPTH,
            (false, true) => Aspect::STENCIL,
            (false, false) => Aspect::COLOR,
        }
    }
}
pub fn kind(internal: u32) -> Option<Kind> {
    let find = |list: &[(u32, F)]| list.iter().find(|f| f.0 == internal).map(|f| f.1);
    let made = |format, depth, stencil, compressed| Some(Kind { format, depth, stencil, compressed });
    match internal {
        0x8F97 => made(F::R8G8B8A8_SNORM, false, false, false),
        0x81A5 => made(F::D16_UNORM, true, false, false),
        0x81A6 => made(F::X8_D24_UNORM_PACK32, true, false, false),
        0x8CAC => made(F::D32_SFLOAT, true, false, false),
        0x8CAD => made(F::D32_SFLOAT_S8_UINT, true, true, false),
        0x88F0 => made(F::D24_UNORM_S8_UINT, true, true, false),
        0x8D48 => made(F::S8_UINT, false, true, false),
        _ => find(&COLORS).map_or_else(|| made(find(&BLOCKS)?, false, false, true), |f| made(f, false, false, false)),
    }
}
/// Bytes of a texel.
fn texel(f: vk::Format) -> u32 {
    match f {
        F::R8_UNORM | F::R8_SINT | F::R8_UINT | F::S8_UINT => 1,
        F::R8G8_UNORM | F::R8G8_SINT | F::R8G8_UINT | F::R16_UNORM | F::R16_SFLOAT | F::R16_SINT | F::R16_UINT | F::D16_UNORM => 2,
        F::R16G16B16A16_SFLOAT | F::R16G16B16A16_UINT | F::R16G16B16A16_SINT | F::R16G16B16A16_UNORM => 8,
        F::R32G32_SFLOAT | F::R32G32_SINT | F::R32G32_UINT | F::D32_SFLOAT_S8_UINT => 8,
        F::R32G32B32A32_SFLOAT | F::R32G32B32A32_UINT | F::R32G32B32A32_SINT => 16,
        _ => 4,
    }
}
/// Bytes of a block of 4 x 4 texels.
fn block(f: vk::Format) -> u32 {
    match f {
        F::BC1_RGB_UNORM_BLOCK | F::BC1_RGBA_UNORM_BLOCK | F::BC1_RGB_SRGB_BLOCK | F::BC1_RGBA_SRGB_BLOCK | F::BC4_UNORM_BLOCK | F::BC4_SNORM_BLOCK => 8,
        _ => 16,
    }
}
fn integer(f: vk::Format) -> bool {
    matches!(f, F::R8_SINT | F::R8_UINT | F::R16_SINT | F::R16_UINT | F::R32_SINT | F::R32_UINT)
        || matches!(f, F::R8G8_SINT | F::R8G8_UINT | F::R16G16_SINT | F::R16G16_UINT | F::R32G32_SINT | F::R32G32_UINT)
        || matches!(f, F::R8G8B8A8_SINT | F::R8G8B8A8_UINT | F::R16G16B16A16_SINT | F::R16G16B16A16_UINT | F::R32G32B32A32_SINT | F::R32G32B32A32_UINT)
        || f == F::S8_UINT
}

/* ---- the game's pixels */
fn components(format: u32) -> usize {
    match format {
        gl::RED | gl::RED_INTEGER | gl::DEPTH_COMPONENT | gl::STENCIL_INDEX | gl::ALPHA => 1,
        gl::RG | gl::RG_INTEGER => 2,
        gl::RGB | gl::BGR => 3,
        _ => 4,
    }
}
/// Bytes of one of the game's pixels.
fn pixel(format: u32, kind: u32) -> usize {
    match kind {
        gl::UNSIGNED_SHORT_4_4_4_4 | gl::UNSIGNED_SHORT_4_4_4_4_REV | 0x8363 | 0x8364 => 2,
        gl::UNSIGNED_INT_8_8_8_8_REV | 0x8035 | gl::UNSIGNED_INT_2_10_10_10_REV | gl::UNSIGNED_INT_10F_11F_11F_REV | 0x84FA | 0x8C3E => 4,
        0x8DAD => 8,
        gl::UNSIGNED_BYTE | gl::BYTE => components(format),
        gl::UNSIGNED_SHORT | gl::SHORT | gl::HALF_FLOAT => 2 * components(format),
        _ => 4 * components(format),
    }
}
/// The nearest 16-bit float, to even when two are as near.
fn half(v: f32) -> u16 {
    let x = v.to_bits();
    let (sign, biased, mantissa) = ((x >> 16 & 0x8000) as u16, x >> 23 & 0xff, x & 0x7f_ffff);
    let round = |kept: u32, rest: u32, middle: u32| kept + u32::from(rest > middle || rest == middle && kept & 1 != 0);
    let exponent = biased as i32 - 127 + 15;
    sign | match exponent {
        _ if biased == 0xff => 0x7c00 | if mantissa != 0 { 0x200 } else { 0 },
        31.. => 0x7c00,
        ..-10 => 0,
        -10..=0 => {
            let (mantissa, shift) = (mantissa | 0x80_0000, (14 - exponent) as u32);
            round(mantissa >> shift, mantissa & ((1 << shift) - 1), 1 << (shift - 1)) as u16
        }
        _ => round((exponent as u32) << 10 | mantissa >> 13, mantissa & 0x1fff, 0x1000) as u16,
    }
}
/// Each pixel of `S` bytes becomes a texel of `D`.
fn each<const S: usize, const D: usize>(from: &[u8], to: &mut [u8], f: impl Fn([u8; S]) -> [u8; D]) {
    for (d, s) in to.as_chunks_mut::<D>().0.iter_mut().zip(from.as_chunks::<S>().0) {
        *d = f(*s);
    }
}
/// One row; false for a combination that has no conversion here.
fn row(f: vk::Format, rgba4: bool, format: u32, kind: u32, from: &[u8], to: &mut [u8]) -> bool {
    let (bytes, shorts, count) = (matches!(kind, gl::UNSIGNED_BYTE | gl::BYTE), matches!(kind, gl::UNSIGNED_SHORT | gl::SHORT), components(format));
    if rgba4 {
        /* n of 15 is exactly n * 17 of 255 */
        let wide = |v: [u8; 4]| v.map(|n| n * 17);
        let parts = |s: [u8; 2]| [s[0] & 15, s[0] >> 4, s[1] & 15, s[1] >> 4];
        let near = |n: u8| ((u32::from(n) * 15 + 127) / 255) as u8;
        match (kind, format) {
            (gl::UNSIGNED_SHORT_4_4_4_4_REV, gl::BGRA) => each(from, to, |s| {
                let [b, g, r, a] = parts(s);
                wide([r, g, b, a])
            }),
            (gl::UNSIGNED_SHORT_4_4_4_4_REV, gl::RGBA) => each(from, to, |s| wide(parts(s))),
            (gl::UNSIGNED_SHORT_4_4_4_4, gl::RGBA) => each(from, to, |s| {
                let [a, b, g, r] = parts(s);
                wide([r, g, b, a])
            }),
            (gl::UNSIGNED_BYTE, gl::RGBA) => each(from, to, |s: [u8; 4]| wide(s.map(near))),
            (gl::UNSIGNED_BYTE, gl::BGRA) => each(from, to, |[b, g, r, a]: [u8; 4]| wide([r, g, b, a].map(near))),
            _ => return false,
        }
        return true;
    }
    let same = match f {
        F::R8G8B8A8_UNORM | F::R8G8B8A8_SRGB | F::R8G8B8A8_UINT | F::R8G8B8A8_SINT | F::R8G8B8A8_SNORM => match (format, kind) {
            (gl::RGBA | gl::RGBA_INTEGER, gl::UNSIGNED_BYTE | gl::BYTE | gl::UNSIGNED_INT_8_8_8_8_REV) => true,
            (gl::BGRA, gl::UNSIGNED_BYTE | gl::UNSIGNED_INT_8_8_8_8_REV) => {
                each(from, to, |[b, g, r, a]: [u8; 4]| [r, g, b, a]);
                return true;
            }
            (gl::RGB, gl::UNSIGNED_BYTE) => {
                each(from, to, |[r, g, b]: [u8; 3]| [r, g, b, 255]);
                return true;
            }
            (gl::BGR, gl::UNSIGNED_BYTE) => {
                each(from, to, |[b, g, r]: [u8; 3]| [r, g, b, 255]);
                return true;
            }
            (gl::RED, gl::UNSIGNED_BYTE) => {
                each(from, to, |[r]: [u8; 1]| [r, 0, 0, 255]);
                return true;
            }
            _ => false,
        },
        F::R8_UNORM | F::R8_UINT | F::R8_SINT => bytes && matches!(format, gl::RED | gl::RED_INTEGER | gl::ALPHA),
        F::R8G8_UNORM | F::R8G8_UINT | F::R8G8_SINT => bytes && matches!(format, gl::RG | gl::RG_INTEGER),
        F::R16_UNORM | F::R16_UINT | F::R16_SINT => shorts && matches!(format, gl::RED | gl::RED_INTEGER),
        F::R16G16_UNORM | F::R16G16_UINT | F::R16G16_SINT => shorts && matches!(format, gl::RG | gl::RG_INTEGER),
        F::R16G16B16A16_UNORM | F::R16G16B16A16_UINT | F::R16G16B16A16_SINT => shorts && matches!(format, gl::RGBA | gl::RGBA_INTEGER),
        F::R16_SFLOAT | F::R16G16_SFLOAT | F::R16G16B16A16_SFLOAT => {
            let wanted = texel(f) as usize / 2;
            if kind == gl::FLOAT && count <= wanted {
                for (d, s) in to.chunks_exact_mut(2 * wanted).zip(from.chunks_exact(4 * count)) {
                    for (k, d) in d.as_chunks_mut::<2>().0.iter_mut().enumerate() {
                        let given = s.as_chunks::<4>().0.get(k).map(|v| f32::from_ne_bytes(*v));
                        *d = half(given.unwrap_or(if k == 3 { 1.0 } else { 0.0 })).to_ne_bytes();
                    }
                }
                return true;
            }
            kind == gl::HALF_FLOAT && count == wanted
        }
        F::R32_SFLOAT | F::R32G32_SFLOAT | F::R32G32B32A32_SFLOAT => {
            if kind == gl::FLOAT && format == gl::RGB && f == F::R32G32B32A32_SFLOAT {
                for (d, s) in to.as_chunks_mut::<16>().0.iter_mut().zip(from.as_chunks::<12>().0) {
                    d[..12].copy_from_slice(s);
                    d[12..].copy_from_slice(&1f32.to_ne_bytes());
                }
                return true;
            }
            kind == gl::FLOAT && count * 4 == texel(f) as usize
        }
        F::R32_UINT | F::R32_SINT | F::R32G32_UINT | F::R32G32_SINT | F::R32G32B32A32_UINT | F::R32G32B32A32_SINT => {
            matches!(kind, gl::UNSIGNED_INT | gl::INT) && count * 4 == texel(f) as usize
        }
        F::A2B10G10R10_UNORM_PACK32 => format == gl::RGBA && kind == gl::UNSIGNED_INT_2_10_10_10_REV,
        F::B10G11R11_UFLOAT_PACK32 => format == gl::RGB && kind == gl::UNSIGNED_INT_10F_11F_11F_REV,
        F::D32_SFLOAT => format == gl::DEPTH_COMPONENT && kind == gl::FLOAT,
        _ => false,
    };
    if same {
        to.copy_from_slice(from);
    }
    same
}

/* ---- images */
const fn stages(list: &[Stage]) -> Stage {
    let (mut all, mut k) = (0, 0);
    while k < list.len() {
        all |= list[k].as_raw();
        k += 1;
    }
    Stage::from_raw(all)
}
const fn accesses(list: &[Access]) -> Access {
    let (mut all, mut k) = (0, 0);
    while k < list.len() {
        all |= list[k].as_raw();
        k += 1;
    }
    Access::from_raw(all)
}
/// Where the game's commands use images.
const USED: Stage = stages(&[Stage::FRAGMENT_SHADER, Stage::VERTEX_SHADER, Stage::COMPUTE_SHADER, Stage::COLOR_ATTACHMENT_OUTPUT, Stage::ALL_TRANSFER]);
const COPIES: Access = accesses(&[Access::TRANSFER_READ, Access::TRANSFER_WRITE]);
/// `tex_barrier_before_transfer` and `tex_barrier_after_transfer` of `vk_gl.h`.
pub const BEFORE: [(Stage, Access); 2] = [(USED, accesses(&[Access::SHADER_READ, Access::COLOR_ATTACHMENT_WRITE, COPIES])), (Stage::ALL_TRANSFER, COPIES)];
pub const AFTER: [(Stage, Access); 2] =
    [(Stage::ALL_TRANSFER, Access::TRANSFER_WRITE), (USED, accesses(&[Access::SHADER_READ, Access::COLOR_ATTACHMENT_READ, Access::TRANSFER_READ]))];

fn view_type(target: u32) -> vk::ImageViewType {
    use vk::ImageViewType as T;
    match target {
        gl::TEXTURE_1D => T::TYPE_1D,
        gl::TEXTURE_1D_ARRAY => T::TYPE_1D_ARRAY,
        gl::TEXTURE_3D => T::TYPE_3D,
        gl::TEXTURE_CUBE_MAP => T::CUBE,
        gl::TEXTURE_CUBE_MAP_ARRAY => T::CUBE_ARRAY,
        gl::TEXTURE_2D_ARRAY => T::TYPE_2D_ARRAY,
        _ => T::TYPE_2D,
    }
}
fn swizzle(gl: u32, own: vk::ComponentSwizzle) -> vk::ComponentSwizzle {
    use vk::ComponentSwizzle as S;
    match gl {
        gl::RED => S::R,
        gl::GREEN => S::G,
        gl::BLUE => S::B,
        gl::ALPHA => S::A,
        0 => S::ZERO,
        1 => S::ONE,
        _ => own,
    }
}

pub struct Executor<'a> {
    pub v: &'a View,
    pub gpu: Gpu<'a>,
}
impl<'a> Executor<'a> {
    /// # Safety
    /// The view of a live executor, on its thread.
    pub unsafe fn new(v: &'a View) -> Self {
        // SAFETY: the caller's.
        Self { v, gpu: unsafe { Gpu::new(&*v.gpu) } }
    }
    pub fn stats<T>(&self, change: impl FnOnce(&mut Stats) -> T) -> T {
        // SAFETY: the executor's own, on its thread, for this change only.
        change(unsafe { &mut *self.v.stats })
    }
    /// The layouts of the bindless table and of a set without anything.
    pub fn fixed_layouts(&self) -> (vk::DescriptorSetLayout, vk::DescriptorSetLayout) {
        // SAFETY: the executor's, on its thread.
        unsafe { (*self.v.shared).layouts() }
    }
    /// What an image of this format in the GPU's own order can be.
    fn can(&self, format: vk::Format) -> Can {
        let (gpu, mut properties) = (&self.gpu, vk::FormatProperties::default());
        call!(gpu.GetPhysicalDeviceFormatProperties(self.v.physical, format, &mut properties));
        properties.optimal_tiling_features
    }
    fn log(&self) -> impl Fn(u32, &str) {
        |severity, text| self.gpu.log(severity, text)
    }

    /// An image for a texture of this target; none after a mistake of the game.
    pub fn create(&self, target: u32, levels: u32, internal: u32, [width, mut height, mut depth]: [u32; 3]) -> Done<Option<Stored>> {
        use vk::{ImageCreateFlags as Flags, ImageType as Type};
        let Some(mut kind) = kind(internal) else {
            self.note(c"tex-format", &format!("texture internal format 0x{internal:x} has no Vulkan mapping"));
            return Err(Status::Unavailable);
        };
        if matches!(kind.format, F::D24_UNORM_S8_UINT | F::X8_D24_UNORM_PACK32) && !self.can(kind.format).contains(Can::DEPTH_STENCIL_ATTACHMENT) {
            kind.format = if kind.stencil { F::D32_SFLOAT_S8_UINT } else { F::D32_SFLOAT };
        }
        let (mut flags, mut layers, mut image_type) = (Flags::empty(), 1, Type::TYPE_2D);
        match target {
            gl::TEXTURE_1D => (image_type, height) = (Type::TYPE_1D, 1),
            gl::TEXTURE_1D_ARRAY => (image_type, layers, height) = (Type::TYPE_1D, height, 1),
            gl::TEXTURE_3D => image_type = Type::TYPE_3D,
            gl::TEXTURE_CUBE_MAP => (flags, layers, depth) = (Flags::CUBE_COMPATIBLE, 6, 1),
            gl::TEXTURE_CUBE_MAP_ARRAY => (flags, layers, depth) = (Flags::CUBE_COMPATIBLE, depth, 1),
            gl::TEXTURE_2D_ARRAY => (layers, depth) = (depth, 1),
            gl::TEXTURE_2D | gl::TEXTURE_RECTANGLE => depth = 1,
            _ => {
                self.note(c"tex-target", &format!("texture storage for target 0x{target:x}"));
                return Err(Status::Unavailable);
            }
        }
        if [width, height, depth, layers, levels].contains(&0) {
            return self.mistake(c"texture storage with a zero dimension");
        }
        let can = self.can(kind.format);
        let mut usage = Usage::SAMPLED | Usage::TRANSFER_SRC | Usage::TRANSFER_DST;
        if kind.depth || kind.stencil {
            usage |= Usage::DEPTH_STENCIL_ATTACHMENT;
        } else if !kind.compressed {
            if can.contains(Can::COLOR_ATTACHMENT) {
                usage |= Usage::COLOR_ATTACHMENT;
            }
            /* views of other formats, which may be written when this one may not */
            flags |= Flags::MUTABLE_FORMAT | Flags::EXTENDED_USAGE;
            if texel(kind.format) >= 4 || can.contains(Can::STORAGE_IMAGE) {
                usage |= Usage::STORAGE;
            }
        }
        let mut info = vk::ImageCreateInfo::default()
            .flags(flags)
            .image_type(image_type)
            .format(kind.format)
            .extent(vk::Extent3D { width, height, depth })
            .mip_levels(levels)
            .array_layers(layers)
            .samples(vk::SampleCountFlags::TYPE_1)
            .usage(usage);
        let (gpu, mut image) = (&self.gpu, vk::Image::null());
        let mut made = call!(gpu.CreateImage(gpu.device, &info, ptr::null(), &mut image));
        if made != vk::Result::SUCCESS && usage.contains(Usage::STORAGE) {
            info.usage &= !Usage::STORAGE;
            made = call!(gpu.CreateImage(gpu.device, &info, ptr::null(), &mut image));
        }
        if made != vk::Result::SUCCESS {
            return Err(refused(&self.log(), made, "vkCreateImage (texture)"));
        }
        let Ok(memory) = gpu.back_image(image) else {
            self.note(c"tex-memory", &format!("no device memory for a {width}x{height}x{depth} texture"));
            return Err(Status::Unavailable);
        };
        self.to_general(image, kind.aspect());
        self.stats(|s| s.images += 1);
        Ok(Some(Stored { image, memory, kind, internal, size: [width, height, depth], layers, levels }))
    }
    fn to_general(&self, image: vk::Image, aspect: vk::ImageAspectFlags) {
        let Ok(cmd) = self.gpu.cmd() else { return };
        self.gpu.end_rendering();
        let any = accesses(&[
            Access::SHADER_READ,
            Access::SHADER_WRITE,
            Access::COLOR_ATTACHMENT_READ,
            Access::COLOR_ATTACHMENT_WRITE,
            Access::DEPTH_STENCIL_ATTACHMENT_READ,
            Access::DEPTH_STENCIL_ATTACHMENT_WRITE,
            COPIES,
        ]);
        let range = vk::ImageSubresourceRange {
            aspect_mask: aspect,
            base_mip_level: 0,
            level_count: vk::REMAINING_MIP_LEVELS,
            base_array_layer: 0,
            layer_count: vk::REMAINING_ARRAY_LAYERS,
        };
        let change = vk::ImageMemoryBarrier2::default()
            .dst_stage_mask(stages(&[Stage::ALL_GRAPHICS, Stage::COMPUTE_SHADER, Stage::ALL_TRANSFER]))
            .dst_access_mask(any)
            .new_layout(vk::ImageLayout::GENERAL)
            .image(image)
            .subresource_range(range);
        self.gpu.counted_barrier(cmd, &[], &[change]);
    }

    /// # Safety
    /// `t` is a texture or null; the game's pixels are there: all the rows its rules for them reach.
    pub unsafe fn upload(&self, t: *const Texture, p: &Texels) -> Done {
        // SAFETY: the caller's; a copy.
        let Some(t) = unsafe { t.as_ref() }.copied().filter(|t| t.allocated) else { return self.mistake(c"upload to a texture without storage") };
        let ([x, mut y, z], [w, mut h, d]) = (p.at, p.size);
        let what = match () {
            () if !t.root.is_null() => c"upload through a texture view",
            () if w == 0 || h == 0 || d == 0 => return Ok(()),
            () if p.pixels.is_null() => c"texture upload without client data (pixel unpack buffers are not used by the image)",
            () if p.level >= t.levels => c"upload to a missing mip level",
            () => c"",
        };
        if !what.is_empty() {
            return self.mistake(what);
        }
        let (mut layer, mut layers, mut deep, mut far) = (0, 1, 1, 0);
        match t.target {
            gl::TEXTURE_3D => (far, deep) = (z, d),
            gl::TEXTURE_1D_ARRAY => (layer, layers, y, h) = (y as u32, h, 0, 1),
            gl::TEXTURE_CUBE_MAP | gl::TEXTURE_2D_ARRAY | gl::TEXTURE_CUBE_MAP_ARRAY => (layer, layers) = (z as u32, d),
            _ => {}
        }
        let compressed = p.compressed != 0;
        if compressed != t.compressed {
            return self.mistake(if compressed { c"compressed upload to an uncompressed texture" } else { c"uncompressed upload to a compressed texture" });
        }
        let (row_bytes, rows) = if compressed {
            (u64::from(w.div_ceil(4)) * u64::from(block(t.format)), u64::from(h.div_ceil(4)) * u64::from(d))
        } else {
            (u64::from(w) * u64::from(texel(t.format)), u64::from(h) * u64::from(d))
        };
        let bytes = row_bytes * rows;
        if compressed && p.compressed_bytes != 0 && p.compressed_bytes < bytes {
            return self.mistake(c"compressed image size smaller than the region");
        }
        let staged = self.gpu.staging(bytes, 16).map_err(|Failed| Status::Unavailable)?;
        // SAFETY: the ring's room of this size, only ours; it may hold old bytes, which are any.
        let to = unsafe { slice::from_raw_parts_mut(staged.mapped.cast::<u8>(), bytes as usize) };
        if compressed {
            // SAFETY: the caller's.
            to.copy_from_slice(unsafe { slice::from_raw_parts(p.pixels, bytes as usize) });
        } else {
            let size = pixel(p.format, p.kind);
            let or = |n: u32, other: u32| if n != 0 { n as usize } else { other as usize };
            let stride = (or(p.row_length, w) * size).next_multiple_of(p.alignment as usize);
            let start = p.skip_rows as usize * stride + p.skip_pixels as usize * size;
            for (n, to) in to.chunks_exact_mut(row_bytes as usize).enumerate() {
                let (slice_at, row_at) = (n / h as usize, n % h as usize);
                let at = start + (slice_at * or(p.image_height, h) + row_at) * stride;
                // SAFETY: the caller's.
                let from = unsafe { slice::from_raw_parts(p.pixels.add(at), w as usize * size) };
                if !row(t.format, t.rgba4, p.format, p.kind, from, to) {
                    let (format, kind, internal) = (p.format, p.kind, t.internal);
                    self.note(
                        c"tex-convert",
                        &format!("texture upload format 0x{format:x} type 0x{kind:x} into internal format 0x{internal:x} is not converted"),
                    );
                    return Err(Status::Unavailable);
                }
            }
        }
        let gpu = &self.gpu;
        let cmd = gpu.cmd().map_err(|Failed| Status::DriverError)?;
        gpu.barrier(BEFORE[0], BEFORE[1]);
        let mut region = vk::BufferImageCopy {
            buffer_offset: staged.offset,
            image_subresource: vk::ImageSubresourceLayers {
                aspect_mask: t.aspect & (vk::ImageAspectFlags::COLOR | vk::ImageAspectFlags::DEPTH),
                mip_level: p.level,
                base_array_layer: layer,
                layer_count: layers,
            },
            image_offset: vk::Offset3D { x, y, z: far },
            image_extent: vk::Extent3D { width: w, height: h, depth: deep },
            ..Default::default()
        };
        if compressed {
            /* whole blocks, but the region ends with the level */
            let left = |size: u32, at: i32| (size >> p.level).max(1).wrapping_sub(at as u32);
            region.image_extent.width = w.min(left(t.width, x));
            region.image_extent.height = h.min(left(t.height, y));
            region.buffer_row_length = w.next_multiple_of(4);
            region.buffer_image_height = h.next_multiple_of(4);
        }
        call!(gpu.CmdCopyBufferToImage(cmd, staged.buffer, t.image, vk::ImageLayout::GENERAL, 1, &region));
        gpu.barrier(AFTER[0], AFTER[1]);
        self.stats(|s| {
            s.uploads += 1;
            s.upload_bytes += bytes;
        });
        Ok(())
    }

    /* views */
    fn new_view(&self, info: &vk::ImageViewCreateInfo) -> Option<vk::ImageView> {
        let (gpu, mut view) = (&self.gpu, vk::ImageView::null());
        let made = call!(gpu.CreateImageView(gpu.device, info, ptr::null(), &mut view)) == vk::Result::SUCCESS;
        if made {
            self.stats(|s| s.image_views += 1);
        }
        made.then_some(view)
    }
    /// A part of an image, for drawing to it, writing or copying.
    pub fn view(&self, of: Shown, p: &Part) -> vk::ImageView {
        /* only the uses its own format has: the image has those of all its views */
        let can = self.can(p.format);
        let uses = [
            (Can::SAMPLED_IMAGE, Usage::SAMPLED),
            (Can::COLOR_ATTACHMENT, Usage::COLOR_ATTACHMENT),
            (Can::DEPTH_STENCIL_ATTACHMENT, Usage::DEPTH_STENCIL_ATTACHMENT),
            (Can::STORAGE_IMAGE, Usage::STORAGE),
        ];
        let usage = uses.iter().filter(|u| can.contains(u.0)).fold(Usage::TRANSFER_SRC | Usage::TRANSFER_DST, |all, u| all | u.1);
        let mut uses = vk::ImageViewUsageCreateInfo::default().usage(usage);
        let range = vk::ImageSubresourceRange {
            aspect_mask: p.aspect,
            base_mip_level: p.level,
            level_count: p.levels,
            base_array_layer: p.layer,
            layer_count: p.layers,
        };
        let mut info = vk::ImageViewCreateInfo::default().image(of.image).view_type(p.kind).format(p.format).subresource_range(range);
        if of.plain {
            info = info.push_next(&mut uses);
        }
        self.new_view(&info).unwrap_or_else(|| {
            let (format, kind) = (p.format.as_raw(), p.kind.as_raw());
            self.note(c"view-fail", &format!("image view (format {format} type {kind}) refused by the driver"));
            vk::ImageView::null()
        })
    }
    /// The view the shaders read the texture through. `of` is its own image or its root's.
    pub fn sampled_view(&self, t: &Texture, of: Shown) -> vk::ImageView {
        use vk::{ComponentSwizzle as S, ImageAspectFlags as Aspect};
        let last = t.levels - 1;
        let base = t.base_level.min(last);
        let top = t.max_level.min(last).max(base);
        let aspect = match (t.depth_format, t.stencil_format) {
            (false, false) => t.aspect,
            (true, stencil) if !stencil || t.depth_or_stencil != gl::STENCIL_INDEX => Aspect::DEPTH,
            _ => Aspect::STENCIL,
        };
        let range = vk::ImageSubresourceRange {
            aspect_mask: aspect,
            base_mip_level: t.first_level + base,
            level_count: top - base + 1,
            base_array_layer: t.first_layer,
            layer_count: t.layers,
        };
        let [r, g, b, a] = t.swizzle;
        let components = vk::ComponentMapping { r: swizzle(r, S::R), g: swizzle(g, S::G), b: swizzle(b, S::B), a: swizzle(a, S::A) };
        let mut uses = vk::ImageViewUsageCreateInfo::default().usage(Usage::SAMPLED);
        let mut info =
            vk::ImageViewCreateInfo::default().image(of.image).view_type(t.view_type).format(t.format).components(components).subresource_range(range);
        if !of.compressed && !t.depth_format && !t.stencil_format {
            info = info.push_next(&mut uses);
        }
        self.new_view(&info).unwrap_or_else(|| {
            self.note(c"sampled-view", &format!("sampled view refused (format {})", t.format.as_raw()));
            vk::ImageView::null()
        })
    }
    /// The texels of a buffer.
    pub fn texels(&self, internal: u32, buffer: vk::Buffer, at: u64, bytes: u64) -> vk::BufferView {
        let format = kind(internal).map_or(F::UNDEFINED, |k| k.format);
        let size = u64::from(texel(format));
        let range = bytes.min(u64::from(self.v.most_texels) * size) / size * size;
        self.gpu.buffer_view(&vk::BufferViewCreateInfo::default().buffer(buffer).format(format).offset(at).range(range)).unwrap_or_else(|Failed| {
            self.note(c"texel-view", "texel buffer view refused");
            vk::BufferView::null()
        })
    }

    /// `whole`: for a texture of whole numbers.
    pub fn sampler(&self, s: &SamplerState, whole: bool) -> vk::Sampler {
        use vk::{BorderColor as Border, Filter, SamplerAddressMode as Mode};
        let nearest = [gl::NEAREST, gl::NEAREST_MIPMAP_NEAREST, gl::NEAREST_MIPMAP_LINEAR];
        let filter = |f: u32| if nearest.contains(&f) { Filter::NEAREST } else { Filter::LINEAR };
        let wrap = |w: u32| match w {
            gl::CLAMP_TO_EDGE => Mode::CLAMP_TO_EDGE,
            gl::CLAMP_TO_BORDER => Mode::CLAMP_TO_BORDER,
            gl::MIRRORED_REPEAT => Mode::MIRRORED_REPEAT,
            gl::MIRROR_CLAMP_TO_EDGE => Mode::MIRROR_CLAMP_TO_EDGE,
            _ => Mode::REPEAT,
        };
        let smooth = [gl::NEAREST_MIPMAP_LINEAR, gl::LINEAR_MIPMAP_LINEAR].contains(&s.min_filter);
        let levels = ![gl::NEAREST, gl::LINEAR].contains(&s.min_filter);
        /* without a filter for the levels only the first is read, and the filter for smaller pictures still applies */
        let lowest = if levels { larger(0.0, s.min_lod) } else { 0.0 };
        let highest = if levels { larger(lowest, s.max_lod) } else { 0.25 };
        let mut info = vk::SamplerCreateInfo::default()
            .mag_filter(filter(s.mag_filter))
            .min_filter(filter(s.min_filter))
            .mipmap_mode(if smooth { vk::SamplerMipmapMode::LINEAR } else { vk::SamplerMipmapMode::NEAREST })
            .address_mode_u(wrap(s.wrap[0]))
            .address_mode_v(wrap(s.wrap[1]))
            .address_mode_w(wrap(s.wrap[2]))
            .mip_lod_bias(larger(-self.v.most_lod_bias, smaller(self.v.most_lod_bias, s.lod_bias)))
            .min_lod(lowest)
            .max_lod(highest);
        if s.max_anisotropy > 1.0 {
            info = info.anisotropy_enable(true).max_anisotropy(smaller(s.max_anisotropy, self.v.most_anisotropy));
        }
        if s.compare_mode == gl::COMPARE_REF_TO_TEXTURE {
            let op = s.compare.wrapping_sub(gl::NEVER);
            info = info.compare_enable(true).compare_op(if op < 8 { vk::CompareOp::from_raw(op as i32) } else { vk::CompareOp::ALWAYS });
        }
        let mut color = vk::SamplerCustomBorderColorCreateInfoEXT::default();
        if s.wrap.contains(&gl::CLAMP_TO_BORDER) {
            let either = |whole_one, other| if whole { whole_one } else { other };
            info.border_color = match s.border {
                [0.0, 0.0, 0.0, 0.0] => either(Border::INT_TRANSPARENT_BLACK, Border::FLOAT_TRANSPARENT_BLACK),
                [0.0, 0.0, 0.0, 1.0] => either(Border::INT_OPAQUE_BLACK, Border::FLOAT_OPAQUE_BLACK),
                [1.0, 1.0, 1.0, 1.0] => either(Border::INT_OPAQUE_WHITE, Border::FLOAT_OPAQUE_WHITE),
                _ if self.v.border_colors != 0 => {
                    color.custom_border_color.float32 = s.border;
                    info = info.push_next(&mut color);
                    Border::FLOAT_CUSTOM_EXT
                }
                _ => {
                    self.no_border(s.border);
                    Border::FLOAT_TRANSPARENT_BLACK
                }
            };
        }
        match self.gpu.sampler(&info) {
            Ok(sampler) => {
                self.stats(|s| s.samplers += 1);
                sampler
            }
            Err(Failed) => {
                self.note(c"sampler", "sampler creation failed");
                vk::Sampler::null()
            }
        }
    }
}
/// As `std::max(a, b)` and `std::min(a, b)`, which keep `a` when `b` is not a number.
fn larger(a: f32, b: f32) -> f32 {
    if a < b { b } else { a }
}
fn smaller(a: f32, b: f32) -> f32 {
    if b < a { b } else { a }
}
