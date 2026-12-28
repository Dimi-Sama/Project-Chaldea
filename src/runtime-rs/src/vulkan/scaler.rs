//! Scaling at present (`FGO_VK_SCALER=bilinear|fsr1`; `vk_scale.cpp` is the C++ version).
//!
//! The game renders at its fixed size into its default framebuffer, menus included. When what it is shown on is larger, the
//! frame is scaled at present:
//! - bilinear: one linear blit;
//! - fsr1: AMD FidelityFX Super Resolution 1, EASU (edge-adaptive upsampling) then RCAS (sharpening, `FGO_VK_FSR_SHARPNESS`
//!   stops, 0.2 when not given), two compute passes made from the official headers, read when the game starts
//!   (scripts/fetch-fsr1.sh, MIT, never committed). Without them bilinear is used.
//!
//! FSR 1 runs on the gamma-encoded frame, as AMD recommends. The game's internal resolution does not change.
//!
//! `FGO_VK_OUTPUT=WxH` (tests, on any display): the frame is scaled to an image of that size, which is then shown in the
//! window, and `FGO_VK_OUTPUT_CAPTURE=n,m` writes it to `output_<n>.bmp` at those presents.
use super::{
    gpu::{Buffer, COLOR, Failed, Gpu, HOST_VISIBLE, Image, Made, Stage},
    picture,
};
use crate::shaders::option;
use ash::vk;
use ash::vk::{AccessFlags2 as Access, PipelineStageFlags2 as On};
use std::{collections::VecDeque, fs, path::Path};

const FORMAT: vk::Format = vk::Format::R8G8B8A8_UNORM;
const COMPUTE: vk::ShaderStageFlags = vk::ShaderStageFlags::COMPUTE;
/// The push constants: four vectors of the pass, then the output's size.
const PUSH: usize = 20;
const HEAD: &str = "#version 450
layout(push_constant) uniform Const { uvec4 con0; uvec4 con1; uvec4 con2; uvec4 con3; uvec4 extent; } pc;
layout(set=0,binding=0) uniform sampler2D src;
layout(set=0,binding=1,rgba8) uniform writeonly image2D dst;
#define A_GPU 1
#define A_GLSL 1
";
const EASU: [&str; 2] = [
    "#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p){ return textureGather(src,p,0); }
AF4 FsrEasuGF(AF2 p){ return textureGather(src,p,1); }
AF4 FsrEasuBF(AF2 p){ return textureGather(src,p,2); }
",
    "void Filter(AU2 pos){ if(pos.x>=pc.extent.x||pos.y>=pc.extent.y)return; AF3 c; FsrEasuF(c,pos,pc.con0,pc.con1,pc.con2,pc.con3); imageStore(dst,ASU2(pos),AF4(c,1.0)); }
",
];
const RCAS: [&str; 2] = [
    "#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p){ return texelFetch(src,p,0); }
void FsrRcasInputF(inout AF1 r,inout AF1 g,inout AF1 b){}
",
    "void Filter(AU2 pos){ if(pos.x>=pc.extent.x||pos.y>=pc.extent.y)return; AF3 c; FsrRcasF(c.r,c.g,c.b,pos,pc.con0); imageStore(dst,ASU2(pos),AF4(c,1.0)); }
",
];
const TAIL: &str = "layout(local_size_x=64) in;
void main(){ AU2 gxy=ARmp8x8(gl_LocalInvocationID.x)+AU2(gl_WorkGroupID.x<<4u,gl_WorkGroupID.y<<4u);
 Filter(gxy); gxy.x+=8u; Filter(gxy); gxy.y+=8u; Filter(gxy); gxy.x-=8u; Filter(gxy); }
";

/// FsrEasuCon of ffx_fsr1.h: the whole of an image of size `from` to size `to`.
fn easu_constants(from: [u32; 2], to: [u32; 2]) -> [u32; 16] {
    let [w, h] = from.map(|n| n as f32);
    let [to_w, to_h] = to.map(|n| 1.0 / n as f32);
    let [x, y] = [1.0 / w, 1.0 / h];
    #[rustfmt::skip]
    let constants = [
        w * to_w, h * to_h, 0.5 * w * to_w - 0.5, 0.5 * h * to_h - 0.5,
        x, y, x, -y,
        -x, 2.0 * y, x, 2.0 * y,
        0.0, 4.0 * y, 0.0, 0.0,
    ];
    constants.map(f32::to_bits)
}
/// FsrRcasCon of ffx_fsr1.h, for a sharpness of 0 (most) to 2 stops: the value as a float, and twice as a half float.
fn rcas_constants(stops: f32) -> [u32; 16] {
    let bits = (-stops).exp2().to_bits();
    let half = ((bits >> 23) - 112) << 10 | (bits & 0x7f_ffff) >> 13; /* a quarter to one: a normal number in both */
    let mut constants = [0; 16];
    constants[..2].copy_from_slice(&[bits, half | half << 16]);
    constants
}

#[derive(Default)]
struct Fsr {
    set_layout: vk::DescriptorSetLayout,
    layout: vk::PipelineLayout,
    pool: vk::DescriptorPool,
    /// EASU, then RCAS.
    pipelines: [vk::Pipeline; 2],
    sets: [vk::DescriptorSet; 2],
}
impl Fsr {
    /// `dir` has the headers. What fails half way stays for `destroy`.
    fn make(&mut self, gpu: &Gpu, dir: &str) -> Made<()> {
        let text = |name: &str| fs::read(Path::new(dir).join(name)).map(|b| String::from_utf8_lossy(&b).into_owned()).ok().filter(|t| !t.is_empty());
        let (Some(common), Some(fsr)) = (text("ffx_a.h"), text("ffx_fsr1.h")) else {
            gpu.log(2, &format!("FSR 1 headers not found in {dir}: bilinear is used"));
            return Err(Failed);
        };
        let kinds = [vk::DescriptorType::COMBINED_IMAGE_SAMPLER, vk::DescriptorType::STORAGE_IMAGE];
        let binding = |n: u32| vk::DescriptorSetLayoutBinding::default().binding(n).descriptor_type(kinds[n as usize]).descriptor_count(1).stage_flags(COMPUTE);
        self.set_layout = gpu.descriptor_set_layout(&vk::DescriptorSetLayoutCreateInfo::default().bindings(&[binding(0), binding(1)]))?;
        let push = [vk::PushConstantRange { stage_flags: COMPUTE, offset: 0, size: 4 * PUSH as u32 }];
        let layouts = [self.set_layout];
        self.layout = gpu.pipeline_layout(&vk::PipelineLayoutCreateInfo::default().set_layouts(&layouts).push_constant_ranges(&push))?;
        for (pipeline, (name, [before, after])) in self.pipelines.iter_mut().zip([("EASU", EASU), ("RCAS", RCAS)]) {
            let source = [HEAD, &common, "\n", before, &fsr, "\n", after, TAIL].concat();
            let module = gpu.shader(&format!("FSR 1 {name}"), Stage::Compute, &source)?;
            let stage = vk::PipelineShaderStageCreateInfo::default().stage(COMPUTE).module(module).name(c"main");
            let made = gpu.compute_pipeline(&vk::ComputePipelineCreateInfo::default().stage(stage).layout(self.layout));
            gpu.destroy_shader(module);
            *pipeline = made?;
        }
        let sizes = kinds.map(|ty| vk::DescriptorPoolSize { ty, descriptor_count: 2 });
        self.pool = gpu.descriptor_pool(&vk::DescriptorPoolCreateInfo::default().max_sets(2).pool_sizes(&sizes))?;
        self.sets = gpu.descriptor_sets(self.pool, self.set_layout)?;
        Ok(())
    }
    /// EASU reads the frame and writes `a`, RCAS reads `a` and writes `b`.
    fn connect(&self, gpu: &Gpu, sampler: vk::Sampler, [frame, a, b]: [vk::ImageView; 3]) {
        let image = |sampler, image_view| [vk::DescriptorImageInfo { sampler, image_view, image_layout: vk::ImageLayout::GENERAL }];
        let none = vk::Sampler::null();
        let images = [image(sampler, frame), image(none, a), image(sampler, a), image(none, b)];
        let kinds = [vk::DescriptorType::COMBINED_IMAGE_SAMPLER, vk::DescriptorType::STORAGE_IMAGE];
        let write = |n: usize| {
            vk::WriteDescriptorSet::default().dst_set(self.sets[n / 2]).dst_binding(n as u32 % 2).descriptor_type(kinds[n % 2]).image_info(&images[n])
        };
        gpu.update_sets(&[write(0), write(1), write(2), write(3)]);
    }
    fn record(&self, gpu: &Gpu, cmd: vk::CommandBuffer, from: [u32; 2], to: [u32; 2], sharpness: f32) {
        let written = (On::COMPUTE_SHADER, Access::SHADER_WRITE);
        let shader = (On::COMPUTE_SHADER, Access::SHADER_READ | Access::SHADER_WRITE);
        let after = [shader, (On::ALL_COMMANDS, Access::MEMORY_READ)];
        gpu.barrier((On::ALL_COMMANDS, Access::MEMORY_WRITE), shader);
        for (n, constants) in [easu_constants(from, to), rcas_constants(sharpness)].into_iter().enumerate() {
            let mut push = [0; PUSH];
            push[..16].copy_from_slice(&constants);
            push[16..18].copy_from_slice(&to);
            gpu.bind(cmd, vk::PipelineBindPoint::COMPUTE, self.pipelines[n], self.layout, self.sets[n]);
            gpu.push_constants(cmd, self.layout, COMPUTE, &push);
            gpu.dispatch(cmd, to.map(|n| n.div_ceil(16)));
            gpu.barrier(written, after[n]);
        }
    }
    fn destroy(self, gpu: &Gpu) {
        for pipeline in self.pipelines {
            gpu.destroy_pipeline(pipeline);
        }
        gpu.destroy_descriptor_pool(self.pool);
        gpu.destroy_pipeline_layout(self.layout);
        gpu.destroy_descriptor_set_layout(self.set_layout);
    }
}

const TIMERS: u32 = 8;
pub struct Scaler {
    fsr: Fsr,
    /// Otherwise bilinear.
    use_fsr: bool,
    sharpness: f32,
    size: [u32; 2],
    /// `FGO_VK_OUTPUT`: `size` is not what it is shown on.
    virtual_output: bool,
    sampler: vk::Sampler,
    /// Between the two passes, and the result.
    images: [Image; 2],
    made_for: [u32; 2],
    source: vk::Image,
    source_view: vk::ImageView,
    timers: vk::QueryPool,
    timer: u32,
    timing: VecDeque<(u32, u64)>,
    gpu_ms: Vec<f32>,
    captures: Vec<u64>,
    dir: String,
    readback: Buffer,
    /// The present to write and what completes its copy.
    pending: Option<(u64, u64)>,
}
/// `WxH`, each 64 to 8192.
fn size(text: &str) -> Option<[u32; 2]> {
    let (w, h) = text.split_once('x')?;
    let h = &h[..h.find(|c: char| !c.is_ascii_digit()).unwrap_or(h.len())];
    let size = [w.trim_start().parse().ok()?, h.parse().ok()?];
    size.iter().all(|n| (64..=8192).contains(n)).then_some(size)
}

impl Scaler {
    /// None when no setting asks for it. `fsr1`: where the build's headers are; none when it was made without.
    pub fn new(gpu: &Gpu, dir: &str, fsr1: Option<&str>) -> Option<Self> {
        let (mode, output) = (option("FGO_VK_SCALER"), option("FGO_VK_OUTPUT"));
        if mode.is_none() && output.is_none() {
            return None;
        }
        let fixed = output.as_deref().and_then(size);
        if let (Some(text), None) = (&output, fixed) {
            gpu.log(2, &format!("FGO_VK_OUTPUT={text} is not WxH: ignored"));
        }
        let mut fsr = Fsr::default();
        let use_fsr = match mode.as_deref() {
            Some("fsr1") => match option("FGO_FSR1_DIR").or(fsr1.map(str::to_owned)).filter(|_| fsr1.is_some()) {
                Some(dir) => fsr.make(gpu, &dir).is_ok(),
                None => {
                    gpu.log(2, "FGO_VK_SCALER=fsr1: this build has no FSR 1 headers (sh scripts/fetch-fsr1.sh, then rebuild): bilinear is used");
                    false
                }
            },
            None | Some("bilinear") => false,
            Some(other) => {
                gpu.log(2, &format!("FGO_VK_SCALER={other} is not bilinear or fsr1: bilinear is used"));
                false
            }
        };
        let edge = vk::SamplerAddressMode::CLAMP_TO_EDGE;
        let sampler = vk::SamplerCreateInfo::default()
            .mag_filter(vk::Filter::LINEAR)
            .min_filter(vk::Filter::LINEAR)
            .mipmap_mode(vk::SamplerMipmapMode::NEAREST)
            .address_mode_u(edge)
            .address_mode_v(edge)
            .address_mode_w(edge)
            .max_lod(0.25);
        let timers = vk::QueryPoolCreateInfo::default().query_type(vk::QueryType::TIMESTAMP).query_count(2 * TIMERS);
        let s = Self {
            fsr,
            use_fsr,
            sharpness: option("FGO_VK_FSR_SHARPNESS").map_or(0.2, |v| v.trim().parse::<f32>().unwrap_or(0.0).clamp(0.0, 2.0)),
            size: fixed.unwrap_or_default(),
            virtual_output: fixed.is_some(),
            sampler: gpu.sampler(&sampler).unwrap_or_default(),
            images: Default::default(),
            made_for: [0; 2],
            source: vk::Image::null(),
            source_view: vk::ImageView::null(),
            timers: gpu.query_pool(&timers).unwrap_or_default(),
            timer: 0,
            timing: VecDeque::new(),
            gpu_ms: Vec::new(),
            captures: option("FGO_VK_OUTPUT_CAPTURE").map(|v| picture::presents(&v)).unwrap_or_default(),
            dir: dir.into(),
            readback: Buffer::default(),
            pending: None,
        };
        let output = fixed.map(|[w, h]| format!(", test output {w}x{h}")).unwrap_or_default();
        gpu.log(1, &format!("presentation scaler: {}{output}", if use_fsr { "FSR 1 (EASU + RCAS)" } else { "bilinear" }));
        Some(s)
    }
    /// The images for this output, made again when it or the frame's image changes, once the GPU is idle.
    fn ensure(&mut self, gpu: &Gpu, source: vk::Image, format: vk::Format, from: [u32; 2]) -> Made<()> {
        if self.images[0].handle != vk::Image::null() && self.made_for == self.size && self.source == source {
            return Ok(());
        }
        gpu.idle();
        self.release_images(gpu);
        self.made_for = [0; 2]; /* until all of it is made */
        let usage = vk::ImageUsageFlags::STORAGE | vk::ImageUsageFlags::SAMPLED | vk::ImageUsageFlags::TRANSFER_SRC | vk::ImageUsageFlags::TRANSFER_DST;
        for image in &mut self.images {
            gpu.image(FORMAT, self.size, usage, image)?;
        }
        self.source_view = gpu.view(source, format)?;
        if self.use_fsr {
            self.fsr.connect(gpu, self.sampler, [self.source_view, self.images[0].view, self.images[1].view]);
        }
        let cmd = gpu.cmd()?;
        /* GENERAL is the renderer's one layout */
        let barriers = [0, 1].map(|n: usize| {
            vk::ImageMemoryBarrier2::default()
                .dst_stage_mask(On::ALL_COMMANDS)
                .dst_access_mask(Access::MEMORY_READ | Access::MEMORY_WRITE)
                .new_layout(vk::ImageLayout::GENERAL)
                .image(self.images[n].handle)
                .subresource_range(COLOR)
        });
        gpu.pipeline_barrier(cmd, &[], &barriers);
        (self.made_for, self.source) = (self.size, source);
        gpu.log(0, &format!("presentation scaler: {}x{} -> {}x{}", from[0], from[1], self.size[0], self.size[1]));
        Ok(())
    }
    /// Records the scaling of the frame (its first row is the lowest one) for a target of this size. The image that has it,
    /// and its size; None when the frame can be presented as it is.
    pub fn scale(&mut self, gpu: &Gpu, frame: vk::Image, format: vk::Format, from: [u32; 2], target: [u32; 2]) -> Option<(vk::Image, [u32; 2])> {
        if !self.virtual_output {
            self.size = target;
            if target == from {
                return None;
            }
        }
        self.ensure(gpu, frame, format, from).ok()?;
        let cmd = gpu.cmd().ok()?;
        gpu.end_rendering();
        let timer = self.timer;
        self.timer = (timer + 1) % TIMERS;
        gpu.reset_queries(self.timers, 2 * timer, 2);
        gpu.timestamp(cmd, On::TOP_OF_PIPE, self.timers, 2 * timer);
        let to = self.size;
        let result = self.images[1].handle;
        if self.use_fsr && to[0] >= from[0] && to[1] >= from[1] && to != from {
            self.fsr.record(gpu, cmd, from, to, self.sharpness);
        } else {
            gpu.barrier((On::ALL_COMMANDS, Access::MEMORY_WRITE), (On::BLIT, Access::TRANSFER_READ | Access::TRANSFER_WRITE));
            gpu.stretch(cmd, (frame, from), (result, to));
            gpu.barrier((On::BLIT, Access::TRANSFER_WRITE), (On::ALL_COMMANDS, Access::MEMORY_READ));
        }
        gpu.timestamp(cmd, On::BOTTOM_OF_PIPE, self.timers, 2 * timer + 1);
        self.timing.push_back((timer, gpu.recording_serial()));
        let present = gpu.presents + 1;
        if self.virtual_output && self.captures.contains(&present) {
            self.capture(gpu, cmd, result, present);
        }
        Some((result, to))
    }
    fn capture(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, image: vk::Image, present: u64) {
        let bytes = u64::from(self.size[0]) * u64::from(self.size[1]) * 4;
        if self.readback.bytes < bytes {
            let cached = HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_CACHED;
            let Ok(buffer) = gpu.buffer(bytes, vk::BufferUsageFlags::TRANSFER_DST, HOST_VISIBLE, cached, true) else { return };
            self.readback = buffer; /* the output's size does not change: there was none */
        }
        gpu.read_image(cmd, image, vk::ImageLayout::GENERAL, self.size, &self.readback);
        self.pending = Some((present, gpu.recording_serial()));
    }
    /// After the frame was submitted: the timers that are done, and the picture `capture` asked for.
    pub fn after_submit(&mut self, gpu: &Gpu) {
        gpu.poll();
        while let Some((timer, _)) = self.timing.pop_front_if(|t| t.1 <= gpu.completed()) {
            if let Ok([start, end]) = gpu.timestamps(self.timers, 2 * timer)
                && end >= start
            {
                self.gpu_ms.push(((end - start) as f64 * f64::from(gpu.timestamp_period) / 1e6) as f32);
            }
        }
        let Some((present, serial)) = self.pending.filter(|_| !self.dir.is_empty()) else { return };
        if gpu.wait(serial).is_err() {
            return;
        }
        let path = format!("{}/output_{present:06}.bmp", self.dir);
        _ = picture::write(Path::new(&path), self.size, self.readback.bytes(self.size[0] as usize * self.size[1] as usize * 4), false, true);
        self.pending = None;
    }
    fn release_images(&mut self, gpu: &Gpu) {
        for image in &mut self.images {
            gpu.free_image(image);
        }
        gpu.destroy_view(self.source_view);
        self.source_view = vk::ImageView::null();
    }
    /// The GPU is idle.
    pub fn destroy(mut self, gpu: &Gpu) {
        if !self.gpu_ms.is_empty() {
            self.gpu_ms.sort_by(f32::total_cmp);
            let n = self.gpu_ms.len();
            let at = |percent: usize| self.gpu_ms[(n * percent / 100).min(n - 1)];
            gpu.log(
                0,
                &format!(
                    "presentation scaler {} {}x{}: GPU {:.3} ms median, {:.3} p95, {:.3} p99 over {n} frames",
                    if self.use_fsr { "FSR 1" } else { "bilinear" },
                    self.made_for[0],
                    self.made_for[1],
                    self.gpu_ms[n / 2],
                    at(95),
                    at(99)
                ),
            );
        }
        self.release_images(gpu);
        gpu.free_buffer(&mut self.readback);
        self.fsr.destroy(gpu);
        gpu.destroy_sampler(self.sampler);
        gpu.destroy_query_pool(self.timers);
    }
}
