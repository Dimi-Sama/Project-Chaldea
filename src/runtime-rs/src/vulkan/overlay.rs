//! The in-game overlay's compositor (`vk_overlay.cpp` is the C++ version; the overlay itself is `crate::overlay`).
//!
//! At present, after the game's frame has been blitted into the swapchain's image, each layer is one quad blended over it
//! (premultiplied alpha) inside the content rectangle: the overlay never scales with the game's picture and never touches
//! the game's own images. The fragment shader reads a layer's pixels from a buffer the CPU writes. Three buffers rotate
//! with the presents: one is written again only after the GPU finished the frame that last read it, and only with the
//! layers that changed since. Nothing is recorded when no layer is visible.
//!
//! `FGO_VK_PRESENT_CAPTURE=n,m,…` (tests) writes the composited image of those presents to `overlay_<n>.bmp`.
use super::{
    gpu::{Buffer, COLOR, Gpu, HOST_VISIBLE, Made, Stage},
    picture,
};
use crate::engine::Layer;
use ash::vk;
use std::{mem, path::Path, slice};

const LAYERS: usize = 4;
const SLOTS: usize = 3;
/// `fgo_overlay_frame`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Frame {
    count: u32,
    layer: [Layer; LAYERS],
}
/// The part of the swapchain's image the game's picture is in.
#[derive(Clone, Copy)]
pub struct Content {
    pub x: i32,
    pub y: i32,
    pub w: u32,
    pub h: u32,
}
const VERTEX: &str = "#version 450
layout(push_constant) uniform PC { ivec4 rect; uvec4 info; vec4 view; } pc;
void main(){ const vec2 c[6]=vec2[](vec2(0,0),vec2(1,0),vec2(0,1),vec2(1,0),vec2(1,1),vec2(0,1));
 vec2 p=vec2(pc.rect.xy)+c[gl_VertexIndex]*vec2(pc.rect.zw); gl_Position=vec4(p/pc.view.xy*2.0-1.0,0.0,1.0); }
";
const FRAGMENT: &str = "#version 450
layout(push_constant) uniform PC { ivec4 rect; uvec4 info; vec4 view; } pc;
layout(std430,set=0,binding=0) readonly buffer Pixels { uint px[]; } b;
layout(location=0) out vec4 color;
void main(){ ivec2 l=ivec2(gl_FragCoord.xy)-pc.rect.xy;
 if(l.x<0||l.y<0||l.x>=pc.rect.z||l.y>=pc.rect.w)discard;
 color=unpackUnorm4x8(b.px[pc.info.x+uint(l.y)*pc.info.y+uint(l.x)]); }
";
/// The push constants: rect, info and view above.
const PUSH: usize = 12;
fn stages() -> vk::ShaderStageFlags {
    vk::ShaderStageFlags::VERTEX | vk::ShaderStageFlags::FRAGMENT
}

/// What a layer's place in a buffer holds.
#[derive(Clone, Copy, PartialEq)]
struct Held {
    pixels: *const u32,
    version: u64,
    size: [u32; 2],
    /// In pixels.
    at: u64,
}
#[derive(Default)]
struct Slot {
    buffer: Buffer,
    set: vk::DescriptorSet,
    /// Of the frame that reads it.
    serial: u64,
    held: [Option<Held>; LAYERS],
}
struct Pipeline {
    handle: vk::Pipeline,
    format: vk::Format,
}
struct Pending {
    present: u64,
    serial: u64,
    size: [u32; 2],
    bgr: bool,
}
#[derive(Default)]
pub struct Overlay {
    failed: bool,
    set_layout: vk::DescriptorSetLayout,
    layout: vk::PipelineLayout,
    pool: vk::DescriptorPool,
    pipeline: Option<Pipeline>,
    slots: [Slot; SLOTS],
    next: usize,
    frame: Vec<Layer>,
    /// One per image of the swapchain.
    views: Vec<(vk::Image, vk::ImageView)>,
    draws: u64,
    uploads: u64,
    upload_bytes: u64,
    waits: u64,
    captures: Vec<u64>,
    readback: Buffer,
    pending: Option<Pending>,
}
fn pixels(l: &Layer) -> u64 {
    u64::from(l.w) * u64::from(l.h)
}

impl Overlay {
    pub fn new() -> Self {
        Self { captures: crate::shaders::option("FGO_VK_PRESENT_CAPTURE").map(|v| picture::presents(&v)).unwrap_or_default(), ..Default::default() }
    }
    /// The layers of the next frames, whose pixels stay until the next call. False: one of them cannot be.
    pub fn set(&mut self, frame: Option<&Frame>) -> bool {
        self.frame = frame.map_or(Vec::new(), |f| f.layer[..(f.count as usize).min(LAYERS)].to_vec());
        let good = self.frame.iter().all(|l| !l.pixels.is_null() && (1..=8192).contains(&l.w) && (1..=8192).contains(&l.h));
        if !good {
            self.frame.clear();
        }
        good
    }
    fn layouts(&mut self, gpu: &Gpu) -> Made<()> {
        let binding = [vk::DescriptorSetLayoutBinding::default()
            .descriptor_type(vk::DescriptorType::STORAGE_BUFFER)
            .descriptor_count(1)
            .stage_flags(vk::ShaderStageFlags::FRAGMENT)];
        self.set_layout = gpu.descriptor_set_layout(&vk::DescriptorSetLayoutCreateInfo::default().bindings(&binding))?;
        let push = [vk::PushConstantRange { stage_flags: stages(), offset: 0, size: 4 * PUSH as u32 }];
        let sets = [self.set_layout];
        self.layout = gpu.pipeline_layout(&vk::PipelineLayoutCreateInfo::default().set_layouts(&sets).push_constant_ranges(&push))?;
        let sizes = [vk::DescriptorPoolSize { ty: vk::DescriptorType::STORAGE_BUFFER, descriptor_count: SLOTS as u32 }];
        self.pool = gpu.descriptor_pool(&vk::DescriptorPoolCreateInfo::default().max_sets(SLOTS as u32).pool_sizes(&sizes))?;
        for (slot, set) in self.slots.iter_mut().zip(gpu.descriptor_sets::<SLOTS>(self.pool, self.set_layout)?) {
            slot.set = set;
        }
        Ok(())
    }
    fn make_pipeline(&self, gpu: &Gpu, modules: [vk::ShaderModule; 2], format: vk::Format) -> Made<vk::Pipeline> {
        let stage = |stage, module| vk::PipelineShaderStageCreateInfo::default().stage(stage).module(module).name(c"main");
        let stages = [stage(vk::ShaderStageFlags::VERTEX, modules[0]), stage(vk::ShaderStageFlags::FRAGMENT, modules[1])];
        let (vertices, depth) = Default::default();
        let assembly = vk::PipelineInputAssemblyStateCreateInfo::default().topology(vk::PrimitiveTopology::TRIANGLE_LIST);
        let viewport = vk::PipelineViewportStateCreateInfo::default().viewport_count(1).scissor_count(1);
        let raster = vk::PipelineRasterizationStateCreateInfo::default().line_width(1.0);
        let samples = vk::PipelineMultisampleStateCreateInfo::default().rasterization_samples(vk::SampleCountFlags::TYPE_1);
        let over = vk::BlendFactor::ONE_MINUS_SRC_ALPHA;
        let blend = [vk::PipelineColorBlendAttachmentState::default()
            .blend_enable(true)
            .src_color_blend_factor(vk::BlendFactor::ONE)
            .dst_color_blend_factor(over)
            .src_alpha_blend_factor(vk::BlendFactor::ONE)
            .dst_alpha_blend_factor(over)
            .color_write_mask(vk::ColorComponentFlags::RGBA)];
        let blending = vk::PipelineColorBlendStateCreateInfo::default().attachments(&blend);
        let dynamic = [vk::DynamicState::VIEWPORT, vk::DynamicState::SCISSOR];
        let dynamic = vk::PipelineDynamicStateCreateInfo::default().dynamic_states(&dynamic);
        let formats = [format];
        let mut rendering = vk::PipelineRenderingCreateInfo::default().color_attachment_formats(&formats);
        gpu.graphics_pipeline(
            &vk::GraphicsPipelineCreateInfo::default()
                .push_next(&mut rendering)
                .stages(&stages)
                .vertex_input_state(&vertices)
                .input_assembly_state(&assembly)
                .viewport_state(&viewport)
                .rasterization_state(&raster)
                .multisample_state(&samples)
                .depth_stencil_state(&depth)
                .color_blend_state(&blending)
                .dynamic_state(&dynamic)
                .layout(self.layout),
        )
    }
    /// The pipeline for the swapchain's format. What failed once is not tried again.
    fn pipeline(&mut self, gpu: &Gpu, format: vk::Format) -> Option<vk::Pipeline> {
        if let Some(p) = self.pipeline.as_ref().filter(|p| p.format == format) {
            return Some(p.handle);
        }
        if self.failed {
            return None;
        }
        if let Some(old) = self.pipeline.take() {
            gpu.idle();
            gpu.destroy_pipeline(old.handle);
        }
        self.failed = true; /* until everything is there */
        if self.layout == vk::PipelineLayout::null() {
            self.layouts(gpu).ok()?;
        }
        let vertex = gpu.shader("overlay vertex", Stage::Vertex, VERTEX);
        let fragment = vertex.and_then(|_| gpu.shader("overlay fragment", Stage::Fragment, FRAGMENT));
        let made = vertex.and_then(|v| self.make_pipeline(gpu, [v, fragment?], format));
        for module in [vertex, fragment].into_iter().flatten() {
            gpu.destroy_shader(module);
        }
        let Ok(handle) = made else {
            gpu.log(2, "in-game overlay unavailable: its pipeline could not be created (the game is drawn without it)");
            return None;
        };
        self.failed = false;
        self.pipeline = Some(Pipeline { handle, format });
        gpu.log(1, &format!("in-game overlay: compositor ready (swapchain format {})", format.as_raw()));
        Some(handle)
    }
    /// Every layer of the frame is in the slot's buffer: a new one when they do not fit.
    fn fill(&mut self, gpu: &Gpu, at: usize) -> Made<()> {
        let s = &mut self.slots[at];
        let need = 4 * self.frame.iter().map(pixels).sum::<u64>();
        if need > s.buffer.bytes {
            gpu.retire_buffer(&mut s.buffer);
            let kind = HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_COHERENT;
            s.buffer = gpu.buffer((need + need / 4).max(1 << 20), vk::BufferUsageFlags::STORAGE_BUFFER, kind, kind, false)?;
            let info = [vk::DescriptorBufferInfo { buffer: s.buffer.handle, offset: 0, range: vk::WHOLE_SIZE }];
            gpu.update_sets(&[vk::WriteDescriptorSet::default().dst_set(s.set).descriptor_type(vk::DescriptorType::STORAGE_BUFFER).buffer_info(&info)]);
            s.held = Default::default();
        }
        let mut at = 0;
        for (l, held) in self.frame.iter().zip(&mut s.held) {
            let now = Some(Held { pixels: l.pixels, version: l.version, size: [l.w, l.h], at });
            if *held != now {
                // SAFETY: `set` was given these pixels, which stay until it is called again.
                s.buffer.write(at, unsafe { slice::from_raw_parts(l.pixels, pixels(l) as usize) });
                *held = now;
                self.uploads += 1;
                self.upload_bytes += 4 * pixels(l);
            }
            at += pixels(l);
        }
        Ok(())
    }
    fn view(&mut self, gpu: &Gpu, image: vk::Image) -> Made<vk::ImageView> {
        if let Some((_, view)) = self.views.iter().find(|v| v.0 == image) {
            return Ok(*view);
        }
        let view = gpu.view(image, gpu.swap_format)?;
        self.views.push((image, view));
        Ok(view)
    }
    /// Records the overlay into the swapchain's image, which is in TRANSFER_DST_OPTIMAL after the frame's blit. True: it is
    /// in COLOR_ATTACHMENT_OPTIMAL now; false: nothing was drawn.
    pub fn draw(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, image: vk::Image, content: Content) -> bool {
        if self.frame.is_empty() || content.w == 0 || content.h == 0 {
            return false;
        }
        let Some(pipeline) = self.pipeline(gpu, gpu.swap_format) else { return false };
        let at = self.next;
        let serial = self.slots[at].serial;
        if serial > gpu.completed() {
            gpu.poll();
            if serial > gpu.completed() {
                self.waits += 1;
                if gpu.wait(serial).is_err() {
                    return false;
                }
            }
        }
        if self.fill(gpu, at).is_err() {
            return false;
        }
        let Ok(view) = self.view(gpu, image) else { return false };
        self.next = (at + 1) % SLOTS;
        self.slots[at].serial = gpu.recording_serial();
        self.record(gpu, cmd, (image, view), content, pipeline, at);
        true
    }
    fn record(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, (image, view): (vk::Image, vk::ImageView), content: Content, pipeline: vk::Pipeline, at: usize) {
        use vk::{AccessFlags2 as Access, PipelineStageFlags2 as On};
        let target = vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL;
        let host = vk::MemoryBarrier2::default()
            .src_stage_mask(On::HOST)
            .src_access_mask(Access::HOST_WRITE)
            .dst_stage_mask(On::FRAGMENT_SHADER)
            .dst_access_mask(Access::SHADER_STORAGE_READ);
        let blitted = vk::ImageMemoryBarrier2::default()
            .src_stage_mask(On::ALL_TRANSFER)
            .src_access_mask(Access::TRANSFER_WRITE)
            .dst_stage_mask(On::COLOR_ATTACHMENT_OUTPUT)
            .dst_access_mask(Access::COLOR_ATTACHMENT_READ | Access::COLOR_ATTACHMENT_WRITE)
            .old_layout(vk::ImageLayout::TRANSFER_DST_OPTIMAL)
            .new_layout(target)
            .image(image)
            .subresource_range(COLOR);
        gpu.counted_barrier(cmd, &[host], &[blitted]);
        let color = [vk::RenderingAttachmentInfo::default()
            .image_view(view)
            .image_layout(target)
            .load_op(vk::AttachmentLoadOp::LOAD)
            .store_op(vk::AttachmentStoreOp::STORE)];
        let area = self.area(content);
        gpu.begin_rendering(cmd, &vk::RenderingInfo::default().render_area(area).layer_count(1).color_attachments(&color));
        gpu.bind(cmd, vk::PipelineBindPoint::GRAPHICS, pipeline, self.layout, self.slots[at].set);
        let [w, h] = [gpu.swap_extent.width as f32, gpu.swap_extent.height as f32];
        gpu.viewport(cmd, &vk::Viewport { x: 0.0, y: 0.0, width: w, height: h, min_depth: 0.0, max_depth: 1.0 }, &area);
        for (l, held) in self.frame.iter().zip(&self.slots[at].held) {
            let first = held.map_or(0, |h| h.at) as u32;
            let [x, y] = [content.x + l.x, content.y + l.y].map(|n| n as u32);
            gpu.push_constants::<PUSH>(cmd, self.layout, stages(), &[x, y, l.w, l.h, first, l.w, 0, 0, w.to_bits(), h.to_bits(), 0, 0]);
            gpu.draw(cmd, 6);
        }
        gpu.finish_rendering(cmd);
        self.draws += 1;
    }
    /// The layers' bounding box inside the content rectangle: only that is loaded and stored.
    fn area(&self, c: Content) -> vk::Rect2D {
        let [mut x0, mut y0, mut x1, mut y1] = [i32::MAX, i32::MAX, i32::MIN, i32::MIN];
        for l in &self.frame {
            let [x, y] = [c.x + l.x, c.y + l.y];
            (x0, y0) = (x0.min(x), y0.min(y));
            (x1, y1) = (x1.max(x + l.w as i32), y1.max(y + l.h as i32));
        }
        (x0, y0) = (x0.max(c.x), y0.max(c.y));
        (x1, y1) = (x1.min(c.x + c.w as i32), y1.min(c.y + c.h as i32));
        if x1 <= x0 || y1 <= y0 {
            (x0, y0, x1, y1) = (c.x, c.y, c.x + 1, c.y + 1);
        }
        vk::Rect2D { offset: vk::Offset2D { x: x0, y: y0 }, extent: vk::Extent2D { width: (x1 - x0) as u32, height: (y1 - y0) as u32 } }
    }
    pub fn wants_capture(&self, present: u64) -> bool {
        self.captures.contains(&present)
    }
    /// Copies the composited image, before it is handed to the display, to a buffer. The layout it is left in.
    pub fn capture(&mut self, gpu: &Gpu, cmd: vk::CommandBuffer, image: vk::Image, layout: vk::ImageLayout, present: u64) -> vk::ImageLayout {
        let size = [gpu.swap_extent.width, gpu.swap_extent.height];
        let bytes = u64::from(size[0]) * u64::from(size[1]) * 4;
        if !gpu.swap_usage.contains(vk::ImageUsageFlags::TRANSFER_SRC) {
            return layout;
        }
        if self.readback.bytes < bytes {
            if self.readback.handle != vk::Buffer::null() {
                gpu.idle();
                gpu.free_buffer(&mut self.readback);
            }
            let cached = HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_CACHED;
            let Ok(buffer) = gpu.buffer(bytes, vk::BufferUsageFlags::TRANSFER_DST, HOST_VISIBLE, cached, false) else { return layout };
            self.readback = buffer;
        }
        let readable = vk::ImageLayout::TRANSFER_SRC_OPTIMAL;
        let drawn = vk::ImageMemoryBarrier2::default()
            .src_stage_mask(vk::PipelineStageFlags2::ALL_COMMANDS)
            .src_access_mask(vk::AccessFlags2::MEMORY_WRITE)
            .dst_stage_mask(vk::PipelineStageFlags2::ALL_TRANSFER)
            .dst_access_mask(vk::AccessFlags2::TRANSFER_READ)
            .old_layout(layout)
            .new_layout(readable)
            .image(image)
            .subresource_range(COLOR);
        gpu.pipeline_barrier(cmd, &[], &[drawn]);
        gpu.read_image(cmd, image, readable, size, &self.readback);
        let bgr = [vk::Format::B8G8R8A8_UNORM, vk::Format::B8G8R8A8_SRGB].contains(&gpu.swap_format);
        self.pending = Some(Pending { present, serial: gpu.recording_serial(), size, bgr });
        readable
    }
    /// Writes the picture `capture` asked for, once the GPU has it.
    pub fn after_present(&mut self, gpu: &Gpu, dir: &str) {
        let Some(p) = self.pending.take() else { return };
        if gpu.wait(p.serial).is_err() {
            return;
        }
        let path = format!("{}/overlay_{:06}.bmp", if dir.is_empty() { "." } else { dir }, p.present);
        let [w, h] = p.size;
        if picture::write(Path::new(&path), p.size, self.readback.bytes(w as usize * h as usize * 4), p.bgr, false).is_ok() {
            gpu.log(1, &format!("present capture {path} ({w}x{h}, overlay included)"));
        }
    }
    /// The swapchain's images are about to go, and the GPU is done with them.
    pub fn swapchain_released(&mut self, gpu: &Gpu) {
        for (_, view) in mem::take(&mut self.views) {
            gpu.destroy_view(view);
        }
    }
    /// The GPU is idle.
    pub fn destroy(mut self, gpu: &Gpu) {
        if self.draws != 0 {
            let Self { draws, uploads, upload_bytes, waits, .. } = self;
            gpu.log(0, &format!("in-game overlay: {draws} frames drawn, {uploads} layer copies ({upload_bytes} bytes), {waits} waits for a slot"));
        }
        self.swapchain_released(gpu);
        for s in &mut self.slots {
            gpu.free_buffer(&mut s.buffer);
        }
        gpu.free_buffer(&mut self.readback);
        if let Some(p) = self.pipeline {
            gpu.destroy_pipeline(p.handle);
        }
        gpu.destroy_descriptor_pool(self.pool);
        gpu.destroy_pipeline_layout(self.layout);
        gpu.destroy_descriptor_set_layout(self.set_layout);
    }
}
