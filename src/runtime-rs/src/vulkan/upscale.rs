//! A temporal upscaler in the game's frame (`vk_temporal.cpp` is the C++ version). `FGO_VK_UPSCALER=fsr2|fsr|dlss`, or a
//! request from the menu; otherwise the game's TAA alone. The vendors' upscalers are C++ (`vk_upscale.h`).
//!
//! The game draws its 3D into a region at the origin of full-size targets, and its TAA, glare and final composite all work
//! inside that region; a plain copy then stretches it to the frame, on which the interface is drawn. The upscaler takes the
//! place of that stretch:
//! 1. at the TAA's draw, the frame's motion and depth are captured, and the game's TAA runs in its own history-reset form
//!    (the current frame only, no sharpening): the jittered samples reach the upscaler unfiltered, and nothing is
//!    accumulated twice;
//! 2. at the copy, the upscaler makes the frame from that region, which is the game's final picture with all its effects.
//!
//! Every input is the game's own and is checked: one that is missing or not as expected leaves the frame to the game, and is
//! counted by its reason. An upscaler that cannot start or record is given up, and the game's TAA continues.
//! - Motion: the TAA's velocity (current minus previous position, stored as v / 8 + 0.5), as previous minus current in parts of
//!   the picture: (0.5 - s) * 4, with 0.5 as it is stored, 32768 / 65535.
//! - Depth: what the frame's linear depth was made from; that pass's constants tell its range, and whether it is reversed.
//! - Jitter: `g_view_from_w_div_proj.yw` of the main camera, times half the render size; its `z` is the field of view.
use super::{
    descriptors::Digits,
    device::setting,
    draws::Calls,
    gpu::{COLOR, COLOR_LAYER, Gpu, Image, Made, Stage, call},
    images::{Done, Executor, Part, Texture, View},
    programs::{self, ProgramState, base},
    temporal::{COPY, Seen, TAA, Temporal},
};
use crate::graphics::{latest_request, latest_temporal, publish_temporal};
use ash::vk::{self, AccessFlags2 as Access, Format as F, PipelineStageFlags2 as On};
use std::{
    cell::Cell,
    collections::{BTreeMap, HashMap, VecDeque},
    ffi::{CStr, c_char, c_void},
    ptr,
    rc::Rc,
    sync::{Mutex, PoisonError},
    time::Instant,
};

/* ---- what is shared with C++ */
/// `UpscaleImage`: always in the GENERAL layout.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Picture {
    image: vk::Image,
    view: vk::ImageView,
    format: vk::Format,
    width: u32,
    height: u32,
}
/// `UpscaleFrame`: one frame's inputs. Rows are in the game's order, the 3D region is at the origin.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Inputs {
    color: Picture,
    depth: Picture,
    motion: Picture,
    output: Picture,
    render: [u32; 2],
    display: [u32; 2],
    jitter: [f32; 2],
    near: f32,
    far: f32,
    field_of_view: f32,
    inverted: bool,
    ms: f32,
    reset: bool,
    sharpness: f32,
}
const _: () = assert!(size_of::<Picture>() == 32 && size_of::<Inputs>() == 184);
/// An `UpscaleBackend`.
type Backend = *mut c_void;
type Text = *mut c_char;
/// `fgo_vk_upscalers` of `vk_gl_rust.cpp`. `why` has room for `WHY` characters.
#[repr(C)]
pub struct Upscalers {
    name: unsafe extern "C" fn(kind: u32) -> *const c_char,
    create: unsafe extern "C" fn(e: *mut c_void, kind: u32, quality: u32, why: Text) -> Backend,
    label: unsafe extern "C" fn(b: Backend) -> *const c_char,
    optimal_scale: unsafe extern "C" fn(b: Backend) -> f32,
    ensure: unsafe extern "C" fn(b: Backend, width: u32, height: u32, inverted: bool, why: Text) -> bool,
    /// Records it in the open command buffer, maybe on the recording thread; `refused` when it could not.
    record:
        unsafe extern "C" fn(e: *mut c_void, b: Backend, f: *const Inputs, refused: unsafe extern "C" fn(to: *mut c_void, why: *const c_char), to: *mut c_void),
    destroy: unsafe extern "C" fn(b: Backend),
}
const WHY: usize = 1024;

/// `UpscalerKind`.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(u32)]
enum Kind {
    Game,
    Fsr2,
    Dlss,
    Ffx,
}
impl Kind {
    /// The settings' number.
    fn number(self) -> u32 {
        match self {
            Self::Game => 0,
            Self::Fsr2 => 2,
            Self::Dlss => 3,
            Self::Ffx => 4,
        }
    }
    fn of(number: u32) -> Self {
        [Self::Fsr2, Self::Dlss, Self::Ffx].into_iter().find(|k| k.number() == number).unwrap_or(Self::Game)
    }
}

/// What converts the game's motion and copies its depth.
#[derive(Default)]
struct Capture {
    set_layout: vk::DescriptorSetLayout,
    layout: vk::PipelineLayout,
    pipeline: vk::Pipeline,
    pool: vk::DescriptorPool,
    sets: [vk::DescriptorSet; SETS],
    next: usize,
    sampler: vk::Sampler,
    /// Null: nothing is measured.
    times: vk::QueryPool,
}
/// A set is written again after this many frames, when the GPU is done with the first.
const SETS: usize = 4;
/// Pairs of timestamps.
const TIMES: u32 = 16;
const COMPUTE: vk::ShaderStageFlags = vk::ShaderStageFlags::COMPUTE;
const KINDS: [vk::DescriptorType; 2] = [vk::DescriptorType::COMBINED_IMAGE_SAMPLER, vk::DescriptorType::STORAGE_IMAGE];
const SHADER: &str = "#version 450
layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=0) uniform sampler2D velocity;
layout(set=0,binding=1,rg16f) uniform writeonly image2D motion;
layout(set=0,binding=2) uniform sampler2D depth;
layout(set=0,binding=3,r32f) uniform writeonly image2D depth_copy;
layout(push_constant) uniform P { ivec2 size; float zero; float scale; } pc;
void main(){ ivec2 p=ivec2(gl_GlobalInvocationID.xy); if(any(greaterThanEqual(p,pc.size)))return;
 vec2 s=texelFetch(velocity,p,0).rg; imageStore(motion,p,vec4((vec2(pc.zero)-s)*pc.scale,0.0,0.0));
 imageStore(depth_copy,p,vec4(texelFetch(depth,p,0).r,0.0,0.0,0.0)); }
";
impl Capture {
    /// What fails half way stays, for `destroy`.
    fn make(&mut self, gpu: &Gpu) -> Made<()> {
        let binding =
            |n: u32| vk::DescriptorSetLayoutBinding::default().binding(n).descriptor_type(KINDS[n as usize % 2]).descriptor_count(1).stage_flags(COMPUTE);
        let bindings = [binding(0), binding(1), binding(2), binding(3)];
        let push = [vk::PushConstantRange { stage_flags: COMPUTE, offset: 0, size: 16 }];
        self.set_layout = gpu.descriptor_set_layout(&vk::DescriptorSetLayoutCreateInfo::default().bindings(&bindings))?;
        let layouts = [self.set_layout];
        self.layout = gpu.pipeline_layout(&vk::PipelineLayoutCreateInfo::default().set_layouts(&layouts).push_constant_ranges(&push))?;
        let module = gpu.shader("temporal upscaler: capture", Stage::Compute, SHADER)?;
        let stage = vk::PipelineShaderStageCreateInfo::default().stage(COMPUTE).module(module).name(c"main");
        let made = gpu.compute_pipeline(&vk::ComputePipelineCreateInfo::default().stage(stage).layout(self.layout));
        gpu.destroy_shader(module);
        self.pipeline = made?;
        let sizes = KINDS.map(|ty| vk::DescriptorPoolSize { ty, descriptor_count: 2 * SETS as u32 });
        self.pool = gpu.descriptor_pool(&vk::DescriptorPoolCreateInfo::default().max_sets(SETS as u32).pool_sizes(&sizes))?;
        self.sets = gpu.descriptor_sets(self.pool, self.set_layout)?;
        let edge = vk::SamplerAddressMode::CLAMP_TO_EDGE;
        self.sampler = gpu.sampler(&vk::SamplerCreateInfo::default().address_mode_u(edge).address_mode_v(edge).address_mode_w(edge))?;
        let times = vk::QueryPoolCreateInfo::default().query_type(vk::QueryType::TIMESTAMP).query_count(2 * TIMES);
        self.times = gpu.query_pool(&times).unwrap_or_default();
        Ok(())
    }
    fn destroy(&mut self, gpu: &Gpu) {
        let old = std::mem::take(self);
        gpu.destroy_pipeline(old.pipeline);
        gpu.destroy_pipeline_layout(old.layout);
        gpu.destroy_descriptor_pool(old.pool);
        gpu.destroy_descriptor_set_layout(old.set_layout);
        gpu.destroy_sampler(old.sampler);
        gpu.destroy_query_pool(old.times);
    }
    /// The game's velocity and depth to our motion and depth, all in the GENERAL layout.
    fn record(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, [velocity, motion, depth, copy]: [vk::ImageView; 4], render: [u32; 2]) {
        let set = self.sets[self.next];
        self.next = (self.next + 1) % SETS;
        let image = |sampler, image_view| [vk::DescriptorImageInfo { sampler, image_view, image_layout: vk::ImageLayout::GENERAL }];
        let none = vk::Sampler::null();
        let images = [image(self.sampler, velocity), image(none, motion), image(self.sampler, depth), image(none, copy)];
        let write = |n: usize| vk::WriteDescriptorSet::default().dst_set(set).dst_binding(n as u32).descriptor_type(KINDS[n % 2]).image_info(&images[n]);
        gpu.update_sets(&[write(0), write(1), write(2), write(3)]);
        gpu.barrier((On::ALL_COMMANDS, Access::MEMORY_WRITE), (On::COMPUTE_SHADER, Access::SHADER_READ | Access::SHADER_WRITE));
        gpu.bind(cmd, vk::PipelineBindPoint::COMPUTE, self.pipeline, self.layout, set);
        gpu.push_constants(cmd, self.layout, COMPUTE, &[render[0], render[1], (32768.0f32 / 65535.0).to_bits(), 4.0f32.to_bits()]);
        gpu.dispatch(cmd, render.map(|n| n.div_ceil(8)));
        gpu.barrier((On::COMPUTE_SHADER, Access::SHADER_WRITE), (On::ALL_COMMANDS, Access::MEMORY_READ));
    }
}

/// An image of ours, and what it was made for.
#[derive(Default)]
struct Kept {
    image: Image,
    format: vk::Format,
    size: [u32; 2],
}
impl Kept {
    fn picture(&self) -> Picture {
        Picture { image: self.image.handle, view: self.image.view, format: self.format, width: self.size[0], height: self.size[1] }
    }
    fn ensure(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, (format, size): (vk::Format, [u32; 2]), usage: vk::ImageUsageFlags, name: &CStr) -> Made<()> {
        if self.image.handle != vk::Image::null() && (self.format, self.size) == (format, size) {
            return Ok(());
        }
        let mut old = std::mem::take(self).image;
        if old.handle != vk::Image::null() {
            gpu.defer(move |gpu| gpu.free_image(&mut old));
        }
        gpu.image(format, size, usage, &mut self.image)?;
        gpu.name(self.image.handle, name);
        let first = vk::ImageMemoryBarrier2::default()
            .dst_stage_mask(On::ALL_COMMANDS)
            .dst_access_mask(Access::MEMORY_READ | Access::MEMORY_WRITE)
            .new_layout(vk::ImageLayout::GENERAL)
            .image(self.image.handle)
            .subresource_range(COLOR)
            .src_queue_family_index(vk::QUEUE_FAMILY_IGNORED)
            .dst_queue_family_index(vk::QUEUE_FAMILY_IGNORED);
        gpu.pipeline_barrier(cmd, &[], &[first]);
        (self.format, self.size) = (format, size);
        Ok(())
    }
}

/// Between two draws of a frame: what the capture tells the copy.
struct Pending {
    present: u64,
    inputs: Inputs,
}
pub struct Upscale {
    want: Kind,
    /// Null: none, or it could not start.
    backend: Backend,
    /// Given up: the game's TAA continues.
    retired: bool,
    sharpness: f32,
    /// The settings' preset this backend was made for.
    quality: u32,
    /// `FGO_VK_UPSCALER_JITTER_SIGN=-1` (diagnostics): the wrong convention, to show what it looks like.
    jitter_sign: f32,
    /// Why recording failed; written on the recording thread. In a box: its place is told to C++.
    refused: Box<Mutex<Option<String>>>,
    capture: Capture,
    motion: Kept,
    depth: Kept,
    /// A copy of the composite's region.
    color: Kept,
    storage: HashMap<vk::Format, bool>,

    pending: Option<Pending>,
    /// The last frame was upscaled, so this one probably will be: the TAA then runs in its reset form.
    last_ok: bool,
    first: bool,
    last_present: u64,
    last_width: u32,
    last_time: Option<Instant>,
    render: [u32; 2],
    display: [u32; 2],

    replaced: u64,
    resets: u64,
    fallbacks: BTreeMap<&'static str, u64>,
    /// Timestamps the GPU has not written yet: the pair, and what completes it (0: its second is not recorded).
    times: VecDeque<(u32, u64)>,
    next_times: u32,
    gpu_ms: Vec<f32>,

    /* changes while playing */
    /// The last request that was looked at.
    request: u32,
    /// One is to be made once the last one is gone: DLSS allows one per device, its end included.
    create: bool,
    retiring: Rc<Cell<u32>>,
    state: u32,
    reason: String,
    switches: u64,
}

fn copied<const N: usize>(text: &str) -> [u8; N] {
    let mut out = [0; N];
    let bytes = &text.as_bytes()[..text.len().min(N - 1)];
    out[..bytes.len()].copy_from_slice(bytes);
    out
}
fn view_of<'a>(x: &'a Executor) -> (&'a Upscalers, &'a View) {
    // SAFETY: the bridge's, which stay for good.
    (unsafe { &*x.host().upscalers }, x.v)
}
/// C's text, when there is one.
///
/// # Safety
/// A C string.
unsafe fn words(s: *const c_char) -> String {
    // SAFETY: the caller's.
    unsafe { CStr::from_ptr(s) }.to_string_lossy().into_owned()
}
fn said(x: &Executor, severity: u32, text: &str) {
    x.gpu.log(severity, &text[..text.floor_char_boundary(1023)]);
}
/// For the user, with an answer of C++'s: what it writes there when it is false or null.
fn asked<T>(f: impl FnOnce(Text) -> T) -> (T, String) {
    let mut why = [0 as c_char; WHY];
    let answer = f(why.as_mut_ptr());
    why[WHY - 1] = 0;
    // SAFETY: it ends above at the latest.
    (answer, unsafe { words(why.as_ptr()) })
}

impl Upscale {
    /// What the environment asks for, or the menu before the first frame.
    fn new(x: &Executor) -> Box<Self> {
        let number = |name: &str| setting(name).map(|v| v.trim().parse::<f32>().unwrap_or(0.0));
        let want = setting("FGO_VK_UPSCALER").unwrap_or_default();
        let want = match want.as_str() {
            "fsr2" => Kind::Fsr2,
            "dlss" => Kind::Dlss,
            "fsr" => Kind::Ffx,
            "" | "off" | "game" | "taa" => Kind::Game,
            other => {
                said(x, 2, &format!("FGO_VK_UPSCALER={other} is not fsr2, fsr, dlss or off: the game's TAA is used"));
                Kind::Game
            }
        };
        let presets = ["follow", "native", "quality", "balanced", "performance", "ultra"];
        let quality = setting("FGO_UPSCALER_QUALITY").and_then(|q| presets.iter().position(|p| *p == q)).unwrap_or(0) as u32;
        let mut u = Box::new(Self {
            want,
            backend: ptr::null_mut(),
            retired: false,
            sharpness: number("FGO_VK_UPSCALER_SHARPNESS").unwrap_or(0.0).clamp(0.0, 1.0),
            quality,
            jitter_sign: if number("FGO_VK_UPSCALER_JITTER_SIGN").is_some_and(|n| n < 0.0) { -1.0 } else { 1.0 },
            refused: Box::default(),
            capture: Capture::default(),
            motion: Kept::default(),
            depth: Kept::default(),
            color: Kept::default(),
            storage: HashMap::new(),
            pending: None,
            last_ok: true,
            first: true,
            last_present: 0,
            last_width: 0,
            last_time: None,
            render: [0; 2],
            display: [0; 2],
            replaced: 0,
            resets: 0,
            fallbacks: BTreeMap::new(),
            times: VecDeque::new(),
            next_times: 0,
            gpu_ms: Vec::new(),
            request: 0,
            create: false,
            retiring: Rc::default(),
            state: 0,
            reason: String::new(),
            switches: 0,
        });
        if latest_request().generation != 0 {
            u.poll(x);
        } else if u.want != Kind::Game {
            u.create(x);
        }
        u
    }
    fn active(&self) -> bool {
        self.want != Kind::Game && !self.retired && !self.backend.is_null()
    }
    /// The upscaler's own name, or that of what is wanted.
    fn label(&self, x: &Executor) -> String {
        let (c, _) = view_of(x);
        // SAFETY: a live backend; both are C strings.
        unsafe { words(if self.backend.is_null() { (c.name)(self.want as u32) } else { (c.label)(self.backend) }) }
    }
    fn optimal_scale(&self, x: &Executor) -> f32 {
        // SAFETY: a live backend.
        if self.backend.is_null() { 0.0 } else { unsafe { (view_of(x).0.optimal_scale)(self.backend) } }
    }
    /// What the menu shows, and the scale of the 3D follows. `state`: 0 none, 1 ready, 2 unavailable or stopped.
    fn publish(&mut self, x: &Executor, state: u32, reason: &str) {
        (self.state, self.reason) = (state, reason.to_owned());
        let mut s = latest_temporal();
        (s.state, s.render, s.output) = (state, self.render, self.display);
        s.gpu_ms = self.gpu_ms.last().copied().unwrap_or(0.0);
        (s.kind, s.quality, s.generation) = (self.want.number(), self.quality, self.request);
        s.optimal_scale = if state == 1 { self.optimal_scale(x) } else { 0.0 };
        (s.label, s.reason) = (copied(&self.label(x)), copied(reason));
        publish_temporal(&s);
    }
    /// Makes the one that is wanted. When that fails the game's TAA continues, and the reason is published.
    fn create(&mut self, x: &Executor) {
        (self.create, self.retired, self.first, self.last_ok) = (false, false, true, false);
        /* a failure was another one's, whose work is over */
        *self.refused.lock().unwrap_or_else(PoisonError::into_inner) = None;
        if self.want == Kind::Game {
            return self.publish(x, 0, "");
        }
        let (c, v) = view_of(x);
        // SAFETY: the executor, on its thread, with the room said.
        let (backend, why) = asked(|why| unsafe { (c.create)(v.executor, self.want as u32, self.quality, why) });
        self.backend = backend;
        let label = self.label(x);
        if backend.is_null() {
            self.retired = true;
            said(x, 2, &format!("temporal upscaler {label} unavailable: {why}; the game's TAA is used"));
            self.publish(x, 2, &why);
        } else {
            let (sharpness, scale) = (self.sharpness, self.optimal_scale(x));
            said(x, 1, &format!("temporal upscaler: {label} upscales the game's final 3D picture (sharpening {sharpness:.2}, SDK render scale {scale:.4})"));
            self.publish(x, 1, "");
        }
    }
    /// A request from the menu: another one, or another preset, takes the place of this one, which goes when the GPU is done
    /// with every frame that used it.
    fn poll(&mut self, x: &Executor) {
        let r = latest_request();
        if r.generation != 0 && r.generation != self.request {
            self.request = r.generation;
            let (want, quality) = (Kind::of(r.upscaler), if r.quality <= 5 { r.quality } else { 0 });
            self.sharpness = (r.sharpness as f32 / 10.0).min(1.0);
            let there = !self.backend.is_null() || want == Kind::Game;
            if want == self.want && (want != Kind::Dlss || quality == self.quality) && there && !self.retired {
                self.quality = quality;
                let (state, reason) = (self.state, std::mem::take(&mut self.reason));
                self.publish(x, state, &reason);
                let (label, sharpness) = (self.label(x), self.sharpness);
                said(x, 1, &format!("temporal upscaler: live request {} keeps {label} (quality {quality}, sharpening {sharpness:.2})", r.generation));
            } else {
                let backend = std::mem::replace(&mut self.backend, ptr::null_mut());
                if !backend.is_null() {
                    let (retiring, destroy) = (self.retiring.clone(), view_of(x).0.destroy);
                    retiring.set(retiring.get() + 1);
                    x.gpu.defer(move |_| {
                        // SAFETY: nothing refers to it any more, and the GPU is done with it.
                        unsafe { destroy(backend) }
                        retiring.set(retiring.get() - 1);
                    });
                }
                // SAFETY: C strings, for good.
                let [from, to] = [self.want, want].map(|k| unsafe { words((view_of(x).0.name)(k as u32)) });
                let text = format!("temporal upscaler: live request {}: {from} -> {to}, quality {quality}", r.generation);
                said(x, 1, &format!("{text} (the current backend is retired after its last frame)"));
                (self.want, self.quality, self.retired, self.create) = (want, quality, false, true);
                self.switches += 1;
                (self.render, self.display) = ([0; 2], [0; 2]);
                self.publish(x, 0, "");
            }
        }
        if self.create && self.retiring.get() == 0 {
            self.create(x);
        }
    }
    /// This frame is the game's.
    fn leave(&mut self, why: &'static str) {
        *self.fallbacks.entry(why).or_default() += 1;
        self.last_ok = false;
    }
    fn can_store(&mut self, x: &Executor, format: vk::Format) -> bool {
        *self.storage.entry(format).or_insert_with(|| {
            let (gpu, mut p) = (&x.gpu, vk::FormatProperties::default());
            call!(gpu.GetPhysicalDeviceFormatProperties(x.v.physical, format, &mut p));
            p.optimal_tiling_features.contains(vk::FormatFeatureFlags::STORAGE_IMAGE)
        })
    }
    /* the GPU's time for the capture and for the upscaler */
    fn time_from(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer) {
        let pool = self.capture.times;
        if pool != vk::QueryPool::null() {
            let n = self.next_times;
            self.next_times = (n + 1) % TIMES;
            call!(gpu.CmdResetQueryPool(cmd, pool, 2 * n, 2));
            gpu.timestamp(cmd, On::TOP_OF_PIPE, pool, 2 * n);
            self.times.push_back((n, 0));
        }
    }
    fn time_to(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer) {
        if let Some((n, serial)) = self.times.back_mut().filter(|t| t.1 == 0) {
            gpu.timestamp(cmd, On::BOTTOM_OF_PIPE, self.capture.times, 2 * *n + 1);
            *serial = gpu.recording_serial();
        }
    }
    fn read_times(&mut self, gpu: &Gpu) {
        let (mut ms, mut any) = (0.0f32, false);
        while let Some((n, _)) = self.times.pop_front_if(|(_, serial)| *serial != 0 && *serial <= gpu.completed()) {
            if let Some([from, to]) = gpu.timestamps(self.capture.times, 2 * n).ok().filter(|[from, to]| to >= from) {
                ms += ((to - from) as f64 * f64::from(gpu.timestamp_period) / 1e6) as f32;
                any = true;
            }
        }
        if any && self.gpu_ms.len() < 400_000 {
            self.gpu_ms.push(ms);
        }
    }
    /// The GPU is done with everything.
    pub fn close(mut self: Box<Self>, x: &Executor) {
        let gpu = &x.gpu;
        if self.switches != 0 {
            said(x, 1, &format!("temporal upscaler: {} live switches in this run", self.switches));
        }
        if self.retiring.get() != 0 {
            gpu.drain(); /* the end of the last one comes before this one's: DLSS allows one per device */
        }
        if self.want != Kind::Game {
            let mut ms = std::mem::take(&mut self.gpu_ms);
            ms.sort_by(f32::total_cmp);
            let at = |percent: usize| ms[(ms.len() * percent / 100).min(ms.len() - 1)];
            let times = if ms.is_empty() {
                "no GPU time".into()
            } else {
                let (median, count) = (ms[ms.len() / 2], ms.len());
                format!("GPU (capture + upscale, in present batches) {median:.3} ms median, {:.3} p95, {:.3} p99 over {count} samples", at(95), at(99))
            };
            let left: Vec<String> = self.fallbacks.iter().map(|(why, n)| format!("{why}: {n}")).collect();
            let left = if left.is_empty() { "none".into() } else { left.join("; ") };
            let ([rw, rh], [ow, oh]) = (self.render, self.display);
            let done = format!("{} frames upscaled ({} history resets, last {rw}x{rh} -> {ow}x{oh})", self.replaced, self.resets);
            said(x, 1, &format!("temporal upscaler {}: {done}, {times}; frames left to the game: {left}", self.label(x)));
        }
        if !self.backend.is_null() {
            // SAFETY: for the last time, and the GPU is done with it.
            unsafe { (view_of(x).0.destroy)(self.backend) }
        }
        for mut kept in [self.motion, self.depth, self.color] {
            gpu.free_image(&mut kept.image);
        }
        self.capture.destroy(gpu);
    }
}
/// The recording thread could not record it: said once, at the next frame.
unsafe extern "C" fn refused(to: *mut c_void, why: *const c_char) {
    // SAFETY: the box of an `Upscale`, which is closed only after everything was recorded; a C string.
    let (to, why) = unsafe { (&*to.cast::<Mutex<Option<String>>>(), words(why)) };
    to.lock().unwrap_or_else(PoisonError::into_inner).get_or_insert(why);
}
/// The whole of a texture, for a shader.
fn whole(t: &Texture, aspect: vk::ImageAspectFlags) -> Part {
    Part { level: 0, levels: 1, layer: 0, layers: 1, kind: vk::ImageViewType::TYPE_2D, aspect, format: t.format }
}
fn size(t: &Texture) -> [u32; 2] {
    [t.width, t.height]
}
/// The near and the far plane that the linear depth's constants mean, and whether the depth is reversed.
fn depth_range([x, y, z, w]: [f32; 4]) -> Option<(f32, f32, bool)> {
    let inverse = |v: f32| if v > 0.0 { 1.0 / v } else { 0.0 };
    let inverted = z > 0.0;
    let (near, far) = if inverted { (z, inverse(w)) } else { (inverse(y), inverse(x + y)) };
    (near > 0.0 && far > near).then_some((near, far, inverted))
}
/// Why the frame is the game's; none: said already.
type Left<T> = Result<T, Option<&'static str>>;
/// The weight of the current frame in the TAA, and its sharpening.
const WEIGHTS: &str = "g_constants[4]";

impl<'a> Calls<'a> {
    /// `glDrawArrays` when the game's TAA or its last copy is what draws. None: a draw like any other.
    pub(super) fn upscale_arrays(&self, t: &Temporal, mode: u32, first: i32, count: u32, instances: u32) -> Option<Done> {
        let mut slot = t.upscale.borrow_mut();
        self.upscale_ready(&mut slot);
        let u = slot.as_mut().filter(|u| u.active())?;
        let p = self.c.programs().program(self.state(|s| s.program));
        // SAFETY: null or a program that lives.
        let (role, known) = unsafe { p.as_ref() }.filter(|p| p.linked).map(|p| (p.role, p.known))?;
        match role {
            TAA => {
                // SAFETY: as above.
                unsafe { self.stage_noted(t, p) }
                t.seen.borrow_mut().taa_draws -= 1; /* the draw itself counts it again */
                u.pending = None;
                // SAFETY: as above.
                let saved = match unsafe { self.capture_inputs(&t.seen.borrow(), u, p, known) } {
                    Ok(saved) => saved?,
                    Err(why) => {
                        why.inspect(|why| u.leave(why));
                        return None;
                    }
                };
                drop(slot); /* the draw looks at the stage, too */
                let done = self.arrays(mode, first, count, instances);
                // SAFETY: as above.
                unsafe { set_weights(p, saved) };
                Some(done)
            }
            COPY => match self.replace_copy(&t.seen.borrow(), u, known) {
                Ok(()) => {
                    self.x.stats(|s| s.draws += 1);
                    self.drawing(|d| d.frame_draws += 1);
                    Some(Ok(()))
                }
                Err(why) => {
                    why.inspect(|why| u.leave(why));
                    None
                }
            },
            _ => None,
        }
    }
    /// It is there, and what the menu asked for last.
    fn upscale_ready(&self, slot: &mut Option<Box<Upscale>>) {
        match slot {
            Some(u) => u.poll(&self.x),
            None => *slot = Some(Upscale::new(&self.x)),
        }
    }
    /// The frame's motion and depth for the upscaler. The answer: the TAA's own weights, when it is to run in its
    /// history-reset form.
    ///
    /// # Safety
    /// A program that lives and is linked.
    unsafe fn capture_inputs(&self, seen: &Seen, u: &mut Upscale, p: *mut ProgramState, known: bool) -> Left<Option<[f32; 2]>> {
        let (x, gpu) = (&self.x, &self.x.gpu);
        let failed = u.refused.lock().unwrap_or_else(PoisonError::into_inner).clone();
        if let Some(why) = failed {
            u.retired = true;
            said(x, 3, &format!("temporal upscaler {} stopped: {why}; the game's TAA continues", u.label(x)));
            u.publish(x, 2, &why);
            return Err(None);
        }
        let need = |ok: bool, why: &'static str| if ok { Ok(()) } else { Err(Some(why)) };
        need(known, "unknown TAA revision")?;
        need(seen.depth_draws != 0, "no depth resolve this frame")?;
        need(seen.camera_draws != 0, "no camera velocity this frame")?;
        let names = [self.bound_texture(0), self.bound_texture(3), self.stage_target(), seen.depth_source()];
        let there = names.map(|n| self.texture_named(n).filter(|t| t.allocated));
        let [Some(color), Some(velocity), Some(out), Some(depth)] = there else { return Err(Some("an input is not allocated")) };
        need(velocity.root.is_null() && depth.root.is_null(), "an input is a texture view")?;
        need(color.format == F::R16G16B16A16_SFLOAT, "colour is not RGBA16F")?;
        need(velocity.format == F::R16G16_UNORM, "velocity is not RG16_UNORM")?;
        need([F::D32_SFLOAT, F::D32_SFLOAT_S8_UINT].contains(&depth.format), "depth is not D32")?;
        let display = size(out);
        need([color, velocity, depth].iter().all(|t| size(t) == display), "inputs and output differ in size")?;
        let mut c = [0.0f32; 20];
        // SAFETY: the caller's.
        need(unsafe { programs::loose_floats(p, "g_constants", &mut c) } == c.len(), "TAA constants not readable")?;
        let ([weight, sharpening], scale) = ([c[16], c[17]], c[18]);
        need((0.25..=1.0001).contains(&scale), "render scale out of range")?;
        let render = display.map(|n| n.min((n as f32 * scale + 0.5) as u32));
        let whole_region = self.state(|s| s.viewport == [0, 0, render[0] as i32, render[1] as i32] && !s.blend[0].enable && !s.scissor_test);
        need(whole_region, "the TAA draw does not cover the 3D region")?;
        let (near, far, inverted) = depth_range(seen.depth).ok_or(Some("depth range not recognised"))?;
        let half = seen.camera[2];
        need(half > 0.001 && half < 100.0, "camera projection not recognised")?;
        let view = |t: &Texture, aspect| {
            // SAFETY: a texture of the executor's, on its thread.
            unsafe { self.c.guest().view(ptr::from_ref(t).cast_mut(), whole(t, aspect)) }
        };
        let views = [view(velocity, vk::ImageAspectFlags::COLOR), view(depth, vk::ImageAspectFlags::DEPTH)];
        need(!views.contains(&vk::ImageView::null()), "an image view was refused")?;
        let cmd = self.cmd();
        need(cmd != vk::CommandBuffer::null(), "no command buffer")?;
        self.end_pass(Some(c"temporal-upscaler"));

        let usage = vk::ImageUsageFlags::STORAGE | vk::ImageUsageFlags::SAMPLED;
        let mut ensure = || {
            if u.capture.pipeline == vk::Pipeline::null() {
                u.capture.make(gpu).inspect_err(|_| u.capture.destroy(gpu))?;
            }
            u.motion.ensure(gpu, cmd, (F::R16G16_SFLOAT, display), usage, c"temporal upscaler motion")?;
            u.depth.ensure(gpu, cmd, (F::R32_SFLOAT, display), usage, c"temporal upscaler depth")
        };
        if ensure().is_err() {
            u.retired = true;
            said(x, 3, "temporal upscaler: its capture images or pipeline could not be created; the game's TAA is used");
            return Err(None);
        }
        u.time_from(gpu, cmd);
        u.capture.record(gpu, cmd, [views[0], u.motion.image.view, views[1], u.depth.image.view], render);
        u.time_to(gpu, cmd);
        self.drawing(|d| d.unbound());

        let jitter = |n: usize, size: u32| -u.jitter_sign * seen.camera[n] * size as f32 * 0.5;
        let inputs = Inputs {
            depth: u.depth.picture(),
            motion: u.motion.picture(),
            render,
            display,
            jitter: [jitter(1, render[0]), jitter(3, render[1])],
            near,
            far,
            field_of_view: 2.0 * half.atan(),
            inverted,
            sharpness: u.sharpness,
            /* the TAA's own weight at 1: the game forgets what was before */
            reset: u.first || weight >= 0.999 || self.presents() != u.last_present + 1 || display[0] != u.last_width,
            ..Inputs::default()
        };
        u.pending = Some(Pending { present: self.presents(), inputs });
        /* in a scene that the upscaler leaves to the game, the game's TAA runs as it is */
        if !u.last_ok {
            return Ok(None);
        }
        // SAFETY: the caller's.
        if !unsafe { set_weights(p, [1.0, 0.0]) } {
            u.pending = None;
            return Err(Some("TAA constant location not found"));
        }
        Ok(Some([weight, sharpening]))
    }
    /// The game's stretch of the 3D region to the frame: the upscaler writes the frame instead.
    fn replace_copy(&self, seen: &Seen, u: &mut Upscale, known: bool) -> Left<()> {
        let (x, gpu) = (&self.x, &self.x.gpu);
        let Some(Pending { mut inputs, .. }) = u.pending.take_if(|p| p.present == self.presents()) else { return Err(None) };
        let need = |ok: bool, why: &'static str| if ok { Ok(()) } else { Err(Some(why)) };
        need(known, "unknown frame copy revision")?;
        let source = self.bound_texture(0);
        if seen.composite_draws == 0 || seen.composite_mixed {
            let none = seen.composite_draws == 0;
            let why = if none { "no composite before the frame copy" } else { "composites of different targets or regions before the frame copy" };
            if u.fallbacks.get(why).is_none_or(|n| *n < 3) {
                let (n, all) = (self.presents() + 1, &seen.composites);
                said(x, 1, &format!("temporal upscaler: present {n}: {why} (copy reads {source}; composites:{all})"));
            }
            return Err(Some(why));
        }
        need(source != 0 && source == seen.composite_target, "the frame copy does not read the composite")?;
        let out = match self.state(|s| s.draw_framebuffer) {
            // SAFETY: the default framebuffer's, for as long as the executor lives.
            0 => unsafe { self.objects(|o| o.color).as_ref() },
            _ => self.texture_named(self.stage_target()),
        };
        let usable = |t: &&Texture| t.allocated && t.root.is_null();
        let (Some(from), Some(out)) = (self.texture_named(source).filter(usable), out.filter(usable)) else { return Err(Some("composite or frame unusable")) };
        need(size(from) == inputs.display && size(out) == inputs.display, "composite or frame size differs from the 3D targets")?;
        let covers = |v: [i32; 4], [w, h]: [u32; 2]| v == [0, 0, w as i32, h as i32];
        need(covers(seen.composite_viewport, inputs.render), "the composite did not draw the 3D region")?;
        let whole_target = self.state(|s| covers(s.viewport, size(out)) && !s.scissor_test && !s.blend[0].enable);
        need(whole_target, "the frame copy does not cover its target")?;
        need(u.can_store(x, out.format), "the frame format is not a storage format here")?;
        let (c, v) = view_of(x);
        let [width, height] = inputs.display;
        // SAFETY: a live backend (`active`), on the executor's thread, with the room said.
        let (ready, why) = asked(|why| unsafe { (c.ensure)(u.backend, width, height, inputs.inverted, why) });
        if !ready {
            u.retired = true;
            said(x, 3, &format!("temporal upscaler {} could not start: {why}; the game's TAA is used", u.label(x)));
            u.publish(x, 2, &why);
            return Err(None);
        }
        let cmd = self.cmd();
        need(cmd != vk::CommandBuffer::null(), "no command buffer")?;
        self.end_pass(Some(c"temporal-upscaler"));
        let usage = vk::ImageUsageFlags::SAMPLED | vk::ImageUsageFlags::TRANSFER_DST | vk::ImageUsageFlags::STORAGE;
        if u.color.ensure(gpu, cmd, (from.format, size(from)), usage, c"temporal upscaler colour").is_err() {
            u.retired = true;
            said(x, 3, "temporal upscaler: its colour image could not be created; the game's TAA is used");
            return Err(None);
        }
        // SAFETY: a texture of the executor's, on its thread.
        let view = unsafe { self.c.guest().view(ptr::from_ref(out).cast_mut(), whole(out, vk::ImageAspectFlags::COLOR)) };
        need(view != vk::ImageView::null(), "frame view refused")?;
        inputs.output = Picture { image: out.image, view, format: out.format, width, height };

        u.time_from(gpu, cmd);
        /* the region is the input; the whole frame is written */
        let extent = vk::Extent3D { width: inputs.render[0], height: inputs.render[1], depth: 1 };
        let region = vk::ImageCopy { src_subresource: COLOR_LAYER, dst_subresource: COLOR_LAYER, extent, ..Default::default() };
        let general = vk::ImageLayout::GENERAL;
        call!(gpu.CmdCopyImage(cmd, from.image, general, u.color.image.handle, general, 1, &region));
        gpu.barrier((On::ALL_TRANSFER, Access::TRANSFER_WRITE), (On::COMPUTE_SHADER, Access::SHADER_READ | Access::SHADER_WRITE));
        inputs.color = u.color.picture();
        let now = Instant::now();
        inputs.ms = u.last_time.replace(now).map_or(16.67, |last| ((now - last).as_secs_f64() * 1000.0).min(100.0) as f32);
        u.resets += u64::from(inputs.reset);
        (u.first, u.last_present, u.last_width) = (false, self.presents(), width);
        (u.render, u.display) = (inputs.render, inputs.display);
        // SAFETY: as above; `refused` gets the box that stays until `close`, when everything was recorded.
        unsafe { (c.record)(v.executor, u.backend, &inputs, refused, ptr::from_ref(&*u.refused).cast_mut().cast()) }
        u.time_to(gpu, cmd);
        self.drawing(|d| d.unbound());
        u.last_ok = true;
        if u.replaced.is_multiple_of(16) {
            u.publish(x, 1, "");
        }
        u.replaced += 1;
        if u.replaced == 1 {
            let Inputs { render: [rw, rh], jitter: [jx, jy], near, far, .. } = inputs;
            let (near, far) = (Digits(near.into(), 3), Digits(far.into(), 3));
            let (kind, degrees) = (if inputs.inverted { "reversed" } else { "standard" }, inputs.field_of_view * 57.29578);
            let sizes = format!("first frame {rw}x{rh} -> {width}x{height}, jitter {jx:.4},{jy:.4} px");
            said(x, 1, &format!("temporal upscaler {}: {sizes}, depth {kind} {near}..{far}, vertical FOV {degrees:.2} deg", u.label(x)));
        }
        Ok(())
    }
    /// The frame is on its way. A request is looked at here, too: it is heard even while no TAA runs.
    pub(super) fn upscale_over(&self, t: &Temporal) {
        let mut slot = t.upscale.borrow_mut();
        if slot.is_none() && latest_request().generation == 0 {
            return;
        }
        self.upscale_ready(&mut slot);
        let Some(u) = slot.as_mut() else { return };
        if u.pending.take_if(|p| p.present == self.presents()).is_some() {
            u.leave("no frame copy after the TAA");
        }
        if u.capture.times != vk::QueryPool::null() {
            u.read_times(&self.x.gpu);
        }
    }
}
/// False: the program has no such number.
///
/// # Safety
/// A program that lives and is linked.
unsafe fn set_weights(p: *mut ProgramState, weights: [f32; 2]) -> bool {
    // SAFETY: the caller's; one pair of numbers.
    unsafe {
        let at = programs::uniform_location(p, WEIGHTS);
        at >= 0 && programs::set_uniform(p, at as u32, 1, 2, base::FLOAT, weights.as_ptr().cast())
    }
}
