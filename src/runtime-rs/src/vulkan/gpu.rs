//! What a piece of the renderer uses of its device: Vulkan's functions, and the services of the backend (memory, the open
//! command buffer, waiting), which are still C++ (`vk_backend.cpp`, given by `vk_present_rust.cpp`).
//!
//! The functions here are called on the device's thread only (`Gpu` cannot leave it), with objects of this device. What
//! else Vulkan asks (an object is destroyed after its last use, a structure says what it means) is up to the callers in
//! this module, as in any renderer; the arrays and structures themselves are borrowed for the call.
use super::{funcs::Funcs, memory::Part, ring::Place};
use crate::{Status, engine::Diagnostics, shaders::glslang};
use ash::vk;
use std::{
    ffi::{CStr, CString, c_char, c_int, c_void},
    mem::MaybeUninit,
    ptr, slice,
};

pub use crate::shaders::Stage;

/// `Allocation` of `vk_internal.h`. `block` is the block's number (`memory::Memory`), or the C++ one's address.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Allocation {
    block: *mut c_void,
    pub memory: vk::DeviceMemory,
    pub offset: u64,
    size: u64,
    mapped: *mut u8,
}
impl Default for Allocation {
    fn default() -> Self {
        Self { block: ptr::null_mut(), memory: vk::DeviceMemory::null(), offset: 0, size: 0, mapped: ptr::null_mut() }
    }
}
impl From<Part> for Allocation {
    fn from(p: Part) -> Self {
        Self { block: ptr::without_provenance_mut(p.block as usize), memory: p.memory, offset: p.offset, size: p.bytes, mapped: p.mapped.cast() }
    }
}
impl Allocation {
    pub fn number(&self) -> u64 {
        self.block.addr() as u64
    }
    pub fn bytes(&self) -> u64 {
        self.size
    }
    /// The CPU's address of this byte of it.
    pub fn at(&self, offset: u64) -> *mut c_void {
        self.mapped.wrapping_add(offset as usize).cast()
    }
}
/// The backend's functions; `d` is its device.
#[repr(C)]
pub struct Services {
    /// The open command buffer, opened on demand; null when that failed.
    cmd: unsafe extern "C" fn(d: *mut c_void) -> vk::CommandBuffer,
    end_rendering: unsafe extern "C" fn(d: *mut c_void),
    barrier: unsafe extern "C" fn(d: *mut c_void, vk::PipelineStageFlags2, vk::AccessFlags2, vk::PipelineStageFlags2, vk::AccessFlags2),
    recording_serial: unsafe extern "C" fn(d: *mut c_void) -> u64,
    poll: unsafe extern "C" fn(d: *mut c_void),
    wait: unsafe extern "C" fn(d: *mut c_void, serial: u64) -> u32,
    /// Everything recorded is submitted by the recording thread, and the device is idle.
    idle: unsafe extern "C" fn(d: *mut c_void),
    memory_type: unsafe extern "C" fn(d: *mut c_void, bits: u32, required: vk::MemoryPropertyFlags, preferred: vk::MemoryPropertyFlags) -> c_int,
    allocate: unsafe extern "C" fn(d: *mut c_void, pool: u32, needs: *const vk::MemoryRequirements, kind: c_int, out: *mut Allocation, address: c_int) -> c_int,
    free: unsafe extern "C" fn(d: *mut c_void, *mut Allocation),
    /// Destroys the buffer and frees its memory once everything recorded so far has completed.
    retire: unsafe extern "C" fn(d: *mut c_void, vk::Buffer, *const Allocation),
    /// Submits what is recorded and waits for all of it.
    finish: unsafe extern "C" fn(d: *mut c_void) -> u32,
    /// Room in the upload ring; 0 when there is none.
    staging: unsafe extern "C" fn(d: *mut c_void, bytes: u64, align: u64, *mut Place) -> c_int,
    /// Calls `run` once everything recorded so far has completed.
    defer: unsafe extern "C" fn(d: *mut c_void, run: unsafe extern "C" fn(*mut c_void), user: *mut c_void),
    /// Submits what is recorded, waits for the device, and does everything deferred.
    drain: unsafe extern "C" fn(d: *mut c_void),
    submit: unsafe extern "C" fn(d: *mut c_void) -> u32,
    /// `late`: not 0 when the time was over first.
    wait_within: unsafe extern "C" fn(d: *mut c_void, serial: u64, timeout: u64, late: *mut c_int) -> u32,
    /// For the validation layer and the tools that look at frames.
    name: unsafe extern "C" fn(d: *mut c_void, kind: vk::ObjectType, object: u64, name: *const c_char),
}
/// `fgo_vk_gpu` of `vk_present_rust.cpp`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct View {
    owner: *mut c_void,
    funcs: *const Funcs,
    services: *const Services,
    pub(super) device: vk::Device,
    log: Diagnostics,
    completed: *const u64,
    barriers: *mut u64,
    /// Frames presented so far.
    pub presents: u64,
    pub swap_format: vk::Format,
    pub swap_extent: vk::Extent2D,
    pub swap_usage: vk::ImageUsageFlags,
    /// Nanoseconds of a timestamp's unit.
    pub timestamp_period: f32,
}

pub const HOST_VISIBLE: vk::MemoryPropertyFlags = vk::MemoryPropertyFlags::HOST_VISIBLE;
/// The memory pools (`MemPool`).
const BUFFERS: u32 = 0;
const IMAGES: u32 = 1;
pub const COLOR: vk::ImageSubresourceRange =
    vk::ImageSubresourceRange { aspect_mask: vk::ImageAspectFlags::COLOR, base_mip_level: 0, level_count: 1, base_array_layer: 0, layer_count: 1 };
pub const COLOR_LAYER: vk::ImageSubresourceLayers =
    vk::ImageSubresourceLayers { aspect_mask: vk::ImageAspectFlags::COLOR, mip_level: 0, base_array_layer: 0, layer_count: 1 };

/// A buffer the CPU reads or writes; null when there is none.
#[derive(Default)]
pub struct Buffer {
    pub handle: vk::Buffer,
    pub(super) memory: Allocation,
    pub bytes: u64,
}
impl Buffer {
    /// Its first bytes, once the GPU is done with them.
    pub fn bytes(&self, count: usize) -> &[u8] {
        assert!(count as u64 <= self.bytes && !self.memory.mapped.is_null());
        // SAFETY: mapped for as long as the buffer lives, and checked above.
        unsafe { slice::from_raw_parts(self.memory.mapped, count) }
    }
    /// Writes values from `at` (in values) on. The GPU is done with this buffer.
    pub fn write(&mut self, at: u64, values: &[u32]) {
        assert!((at + values.len() as u64) * 4 <= self.bytes && !self.memory.mapped.is_null());
        // SAFETY: as above; the values are elsewhere.
        unsafe { ptr::copy_nonoverlapping(values.as_ptr(), self.memory.mapped.cast::<u32>().add(at as usize), values.len()) }
    }
}
/// An image of this renderer, with a view of it.
#[derive(Default)]
pub struct Image {
    pub handle: vk::Image,
    memory: Allocation,
    pub view: vk::ImageView,
}
/// What cannot be made. The backend has logged what the driver said, where that helps.
#[derive(Clone, Copy, Debug)]
pub struct Failed;
pub type Made<T> = Result<T, Failed>;

/// Calls a function of the table on the device. One the driver does not have is a mistake of the device's creation.
macro_rules! call {
    ($gpu:ident.$name:ident($($arg:expr),*)) => {{
        let f = $gpu.funcs().$name.expect(stringify!($name));
        // SAFETY: the module's first lines.
        unsafe { f($($arg),*) }
    }};
}
pub(super) use call;
macro_rules! make {
    ($($(#[$doc:meta])* $name:ident: $vk:ident($info:ident) -> $made:ident;)*) => {$(
        $(#[$doc])*
        pub fn $name(&self, info: &vk::$info) -> Made<vk::$made> {
            let mut made = vk::$made::null();
            done(call!(self.$vk(self.v.device, info, ptr::null(), &mut made)))?;
            Ok(made)
        }
    )*};
}
macro_rules! destroy {
    ($($name:ident: $vk:ident($kind:ident);)*) => {$(
        /// None is fine.
        pub fn $name(&self, object: vk::$kind) {
            if object != vk::$kind::null() {
                call!(self.$vk(self.v.device, object, ptr::null()))
            }
        }
    )*};
}
fn done(result: vk::Result) -> Made<()> {
    if result == vk::Result::SUCCESS { Ok(()) } else { Err(Failed) }
}

pub struct Gpu<'a> {
    v: &'a View,
}
impl std::ops::Deref for Gpu<'_> {
    type Target = View;
    fn deref(&self) -> &View {
        self.v
    }
}
impl<'a> Gpu<'a> {
    /// # Safety
    /// A view of a live device, on its thread, whose services accept its `owner`.
    pub unsafe fn new(v: &'a View) -> Self {
        Self { v }
    }
    pub(super) fn funcs(&self) -> &Funcs {
        // SAFETY: the device's table.
        unsafe { &*self.v.funcs }
    }
    fn services(&self) -> &Services {
        // SAFETY: the backend's, for good.
        unsafe { &*self.v.services }
    }
    /// 0 information, 1 notable, 2 a problem.
    pub fn log(&self, severity: u32, message: &str) {
        let text = CString::new(message.replace('\0', " ")).unwrap_or_default();
        if let Some(write) = self.v.log.write {
            // SAFETY: the callback that came with `user`.
            unsafe { write(self.v.log.user, severity, text.as_ptr()) }
        }
    }

    /* the backend */
    pub fn cmd(&self) -> Made<vk::CommandBuffer> {
        // SAFETY: `new`; likewise below.
        let cmd = unsafe { (self.services().cmd)(self.v.owner) };
        if cmd == vk::CommandBuffer::null() { Err(Failed) } else { Ok(cmd) }
    }
    pub fn end_rendering(&self) {
        // SAFETY: `new`.
        unsafe { (self.services().end_rendering)(self.v.owner) }
    }
    pub fn barrier(&self, from: (vk::PipelineStageFlags2, vk::AccessFlags2), to: (vk::PipelineStageFlags2, vk::AccessFlags2)) {
        // SAFETY: `new`.
        unsafe { (self.services().barrier)(self.v.owner, from.0, from.1, to.0, to.1) }
    }
    /// What completes the work being recorded.
    pub fn recording_serial(&self) -> u64 {
        // SAFETY: `new`.
        unsafe { (self.services().recording_serial)(self.v.owner) }
    }
    /// The last serial known to be complete.
    pub fn completed(&self) -> u64 {
        // SAFETY: a number of the device, which `poll` and `wait` change on this thread.
        unsafe { self.v.completed.read() }
    }
    pub fn poll(&self) {
        // SAFETY: `new`.
        unsafe { (self.services().poll)(self.v.owner) }
    }
    pub fn wait(&self, serial: u64) -> Made<()> {
        self.wait_for(serial).map_err(|_| Failed)
    }
    /// The same, with the reason.
    pub fn wait_for(&self, serial: u64) -> Result<(), Status> {
        // SAFETY: `new`.
        Status::check(unsafe { (self.services().wait)(self.v.owner, serial) })
    }
    /// The same, for some nanoseconds; false when that was not enough.
    pub fn wait_within(&self, serial: u64, timeout: u64) -> Result<bool, Status> {
        let mut late = 0;
        // SAFETY: `new`.
        Status::check(unsafe { (self.services().wait_within)(self.v.owner, serial, timeout, &mut late) })?;
        Ok(late == 0)
    }
    /// Everything recorded so far goes to the GPU.
    pub fn submit(&self) -> Result<(), Status> {
        // SAFETY: `new`.
        Status::check(unsafe { (self.services().submit)(self.v.owner) })
    }
    /// What the validation layer calls it.
    pub fn name<T: vk::Handle>(&self, object: T, name: &CStr) {
        // SAFETY: `new`.
        unsafe { (self.services().name)(self.v.owner, T::TYPE, object.as_raw(), name.as_ptr()) }
    }
    pub fn finish(&self) -> Result<(), Status> {
        // SAFETY: `new`.
        Status::check(unsafe { (self.services().finish)(self.v.owner) })
    }
    /// Room for the CPU to write to, until what is being recorded completes.
    pub fn staging(&self, bytes: u64, align: u64) -> Made<Place> {
        let mut place = MaybeUninit::uninit();
        // SAFETY: `new`; written when the answer is not 0.
        unsafe { if (self.services().staging)(self.v.owner, bytes, align, place.as_mut_ptr()) != 0 { Ok(place.assume_init()) } else { Err(Failed) } }
    }
    /// Does this once everything recorded so far has completed.
    pub fn defer<Later: FnOnce(&Gpu) + 'static>(&self, later: Later) {
        unsafe extern "C" fn run<Later: FnOnce(&Gpu)>(user: *mut c_void) {
            // SAFETY: the box below, once; the device is there, as for `new`, and what the view points to is the device's.
            let (view, later) = unsafe { *Box::from_raw(user.cast::<(View, Later)>()) };
            // SAFETY: as above.
            later(&unsafe { Gpu::new(&view) });
        }
        let user = Box::into_raw(Box::new((*self.v, later)));
        // SAFETY: `new`; `run` gets what it wants.
        unsafe { (self.services().defer)(self.v.owner, run::<Later>, user.cast()) }
    }
    pub fn drain(&self) {
        // SAFETY: `new`.
        unsafe { (self.services().drain)(self.v.owner) }
    }
    pub fn idle(&self) {
        // SAFETY: `new`.
        unsafe { (self.services().idle)(self.v.owner) }
    }
    /// One more barrier recorded without the backend.
    fn count_barrier(&self) {
        // SAFETY: a number of the device, on its thread.
        unsafe { *self.v.barriers += 1 }
    }

    /* memory */
    fn allocate(
        &self,
        pool: u32,
        needs: &vk::MemoryRequirements,
        required: vk::MemoryPropertyFlags,
        preferred: vk::MemoryPropertyFlags,
        address: bool,
    ) -> Made<Allocation> {
        let mut out = Allocation::default();
        // SAFETY: `new`; the backend refuses a type below 0.
        let ok = unsafe {
            let kind = (self.services().memory_type)(self.v.owner, needs.memory_type_bits, required, preferred);
            (self.services().allocate)(self.v.owner, pool, needs, kind, &mut out, address.into())
        };
        if ok != 0 { Ok(out) } else { Err(Failed) }
    }
    pub(super) fn free(&self, memory: &mut Allocation) {
        // SAFETY: `new`; memory of this device or none.
        unsafe { (self.services().free)(self.v.owner, memory) }
    }
    /// One without memory: for `back_buffer`.
    pub fn bare_buffer(&self, bytes: u64, usage: vk::BufferUsageFlags) -> Made<vk::Buffer> {
        let info = vk::BufferCreateInfo::default().size(bytes).usage(usage);
        let mut handle = vk::Buffer::null();
        done(call!(self.CreateBuffer(self.v.device, &info, ptr::null(), &mut handle)))?;
        Ok(handle)
    }
    /// Gives it memory; destroys it when there is none.
    pub fn back_buffer(&self, handle: vk::Buffer, required: vk::MemoryPropertyFlags, preferred: vk::MemoryPropertyFlags, address: bool) -> Made<Allocation> {
        let mut needs = vk::MemoryRequirements::default();
        call!(self.GetBufferMemoryRequirements(self.v.device, handle, &mut needs));
        let memory = self.allocate(BUFFERS, &needs, required, preferred, address).inspect_err(|_| {
            call!(self.DestroyBuffer(self.v.device, handle, ptr::null()));
        })?;
        _ = call!(self.BindBufferMemory(self.v.device, handle, memory.memory, memory.offset));
        Ok(memory)
    }
    /// The shaders' address of it.
    pub fn address(&self, buffer: vk::Buffer) -> u64 {
        call!(self.GetBufferDeviceAddress(self.v.device, &vk::BufferDeviceAddressInfo::default().buffer(buffer)))
    }
    /// A buffer the CPU sees, in memory of this kind if there is some.
    pub fn buffer(
        &self,
        bytes: u64,
        usage: vk::BufferUsageFlags,
        required: vk::MemoryPropertyFlags,
        preferred: vk::MemoryPropertyFlags,
        address: bool,
    ) -> Made<Buffer> {
        let info = vk::BufferCreateInfo::default().size(bytes).usage(usage);
        let mut b = Buffer { bytes, ..Default::default() };
        done(call!(self.CreateBuffer(self.v.device, &info, ptr::null(), &mut b.handle)))?;
        let mut needs = vk::MemoryRequirements::default();
        call!(self.GetBufferMemoryRequirements(self.v.device, b.handle, &mut needs));
        match self.allocate(BUFFERS, &needs, required, preferred, address) {
            Ok(memory) => b.memory = memory,
            Err(e) => {
                self.free_buffer(&mut b);
                return Err(e);
            }
        }
        if b.memory.mapped.is_null() {
            self.free_buffer(&mut b);
            return Err(Failed);
        }
        _ = call!(self.BindBufferMemory(self.v.device, b.handle, b.memory.memory, b.memory.offset));
        Ok(b)
    }
    /// The GPU is done with it.
    pub fn free_buffer(&self, b: &mut Buffer) {
        if b.handle != vk::Buffer::null() {
            call!(self.DestroyBuffer(self.v.device, b.handle, ptr::null()));
            self.free(&mut b.memory);
        }
        *b = Buffer::default();
    }
    /// Frees it when the GPU is done with everything recorded so far.
    pub fn retire_buffer(&self, b: &mut Buffer) {
        if b.handle != vk::Buffer::null() {
            // SAFETY: `new`; the backend owns both from here on.
            unsafe { (self.services().retire)(self.v.owner, b.handle, &b.memory) }
        }
        *b = Buffer::default();
    }
    /// An image in the device's memory. When its view fails the image stays, for `free_image`.
    pub fn image(&self, format: vk::Format, [width, height]: [u32; 2], usage: vk::ImageUsageFlags, out: &mut Image) -> Made<()> {
        let info = vk::ImageCreateInfo::default()
            .image_type(vk::ImageType::TYPE_2D)
            .format(format)
            .extent(vk::Extent3D { width, height, depth: 1 })
            .mip_levels(1)
            .array_layers(1)
            .samples(vk::SampleCountFlags::TYPE_1)
            .usage(usage);
        done(call!(self.CreateImage(self.v.device, &info, ptr::null(), &mut out.handle)))?;
        match self.back_image(out.handle) {
            Ok(memory) => out.memory = memory,
            Err(e) => {
                out.handle = vk::Image::null();
                return Err(e);
            }
        }
        out.view = self.view(out.handle, format)?;
        Ok(())
    }
    /// Gives an image the device's memory; destroys it when there is none.
    pub fn back_image(&self, handle: vk::Image) -> Made<Allocation> {
        let mut needs = vk::MemoryRequirements::default();
        call!(self.GetImageMemoryRequirements(self.v.device, handle, &mut needs));
        let local = vk::MemoryPropertyFlags::DEVICE_LOCAL;
        let memory = self.allocate(IMAGES, &needs, local, local, false).inspect_err(|_| {
            call!(self.DestroyImage(self.v.device, handle, ptr::null()));
        })?;
        _ = call!(self.BindImageMemory(self.v.device, handle, memory.memory, memory.offset));
        Ok(memory)
    }
    /// The GPU is done with it.
    pub fn free_image(&self, i: &mut Image) {
        self.destroy_view(i.view);
        if i.handle != vk::Image::null() {
            call!(self.DestroyImage(self.v.device, i.handle, ptr::null()));
            self.free(&mut i.memory);
        }
        *i = Image::default();
    }

    /* objects */
    make! {
        descriptor_set_layout: CreateDescriptorSetLayout(DescriptorSetLayoutCreateInfo) -> DescriptorSetLayout;
        pipeline_layout: CreatePipelineLayout(PipelineLayoutCreateInfo) -> PipelineLayout;
        descriptor_pool: CreateDescriptorPool(DescriptorPoolCreateInfo) -> DescriptorPool;
        sampler: CreateSampler(SamplerCreateInfo) -> Sampler;
        buffer_view: CreateBufferView(BufferViewCreateInfo) -> BufferView;
        query_pool: CreateQueryPool(QueryPoolCreateInfo) -> QueryPool;
        shader_module: CreateShaderModule(ShaderModuleCreateInfo) -> ShaderModule;
    }
    destroy! {
        destroy_view: DestroyImageView(ImageView);
        destroy_image: DestroyImage(Image);
        destroy_buffer_view: DestroyBufferView(BufferView);
        destroy_descriptor_set_layout: DestroyDescriptorSetLayout(DescriptorSetLayout);
        destroy_pipeline_layout: DestroyPipelineLayout(PipelineLayout);
        destroy_descriptor_pool: DestroyDescriptorPool(DescriptorPool);
        destroy_sampler: DestroySampler(Sampler);
        destroy_query_pool: DestroyQueryPool(QueryPool);
        destroy_pipeline: DestroyPipeline(Pipeline);
        destroy_shader: DestroyShaderModule(ShaderModule);
        destroy_pipeline_cache: DestroyPipelineCache(PipelineCache);
    }
    pub fn view(&self, image: vk::Image, format: vk::Format) -> Made<vk::ImageView> {
        let info = vk::ImageViewCreateInfo::default().image(image).view_type(vk::ImageViewType::TYPE_2D).format(format).subresource_range(COLOR);
        let mut view = vk::ImageView::null();
        done(call!(self.CreateImageView(self.v.device, &info, ptr::null(), &mut view)))?;
        Ok(view)
    }
    /// The renderer's own shader. `name` is for the log.
    pub fn shader(&self, name: &str, stage: Stage, source: &str) -> Made<vk::ShaderModule> {
        let words = glslang::owned(stage, source).map_err(|log| {
            self.log(2, &format!("{name} shader did not compile: {}", log.chars().take(400).collect::<String>()));
            Failed
        })?;
        self.shader_module(&vk::ShaderModuleCreateInfo::default().code(&words))
    }
    pub fn graphics_pipeline(&self, info: &vk::GraphicsPipelineCreateInfo) -> Made<vk::Pipeline> {
        let (result, made) = self.graphics_pipeline_with(vk::PipelineCache::null(), info);
        done(result)?;
        Ok(made)
    }
    /// With the driver's answer.
    pub fn graphics_pipeline_with(&self, cache: vk::PipelineCache, info: &vk::GraphicsPipelineCreateInfo) -> (vk::Result, vk::Pipeline) {
        let mut made = vk::Pipeline::null();
        (call!(self.CreateGraphicsPipelines(self.v.device, cache, 1, info, ptr::null(), &mut made)), made)
    }
    pub fn compute_pipeline(&self, info: &vk::ComputePipelineCreateInfo) -> Made<vk::Pipeline> {
        self.compute_pipeline_with(vk::PipelineCache::null(), info)
    }
    pub fn compute_pipeline_with(&self, cache: vk::PipelineCache, info: &vk::ComputePipelineCreateInfo) -> Made<vk::Pipeline> {
        let mut made = vk::Pipeline::null();
        done(call!(self.CreateComputePipelines(self.v.device, cache, 1, info, ptr::null(), &mut made)))?;
        Ok(made)
    }
    /// `N` sets of the same layout.
    pub fn descriptor_sets<const N: usize>(&self, pool: vk::DescriptorPool, layout: vk::DescriptorSetLayout) -> Made<[vk::DescriptorSet; N]> {
        let layouts = [layout; N];
        let info = vk::DescriptorSetAllocateInfo::default().descriptor_pool(pool).set_layouts(&layouts);
        let mut sets = [vk::DescriptorSet::null(); N];
        done(call!(self.AllocateDescriptorSets(self.v.device, &info, sets.as_mut_ptr())))?;
        Ok(sets)
    }
    /// The sets are not in use.
    pub fn update_sets(&self, writes: &[vk::WriteDescriptorSet]) {
        call!(self.UpdateDescriptorSets(self.v.device, writes.len() as u32, writes.as_ptr(), 0, ptr::null()));
    }
    pub fn reset_queries(&self, pool: vk::QueryPool, first: u32, count: u32) {
        call!(self.ResetQueryPool(self.v.device, pool, first, count));
    }
    /// Two timestamps, when both are there.
    pub fn timestamps(&self, pool: vk::QueryPool, first: u32) -> Made<[u64; 2]> {
        let mut t = [0u64; 2];
        done(call!(self.GetQueryPoolResults(self.v.device, pool, first, 2, 16, t.as_mut_ptr().cast(), 8, vk::QueryResultFlags::TYPE_64)))?;
        Ok(t)
    }

    /* commands */
    pub fn pipeline_barrier(&self, cmd: vk::CommandBuffer, memory: &[vk::MemoryBarrier2], images: &[vk::ImageMemoryBarrier2]) {
        let info = vk::DependencyInfo::default().memory_barriers(memory).image_memory_barriers(images);
        call!(self.CmdPipelineBarrier2(cmd, &info));
    }
    pub fn counted_barrier(&self, cmd: vk::CommandBuffer, memory: &[vk::MemoryBarrier2], images: &[vk::ImageMemoryBarrier2]) {
        self.pipeline_barrier(cmd, memory, images);
        self.count_barrier();
    }
    pub fn bind(&self, cmd: vk::CommandBuffer, point: vk::PipelineBindPoint, pipeline: vk::Pipeline, layout: vk::PipelineLayout, set: vk::DescriptorSet) {
        call!(self.CmdBindPipeline(cmd, point, pipeline));
        call!(self.CmdBindDescriptorSets(cmd, point, layout, 0, 1, &set, 0, ptr::null()));
    }
    /// The block is made of 32-bit values, without holes.
    pub fn push_constants<const N: usize>(&self, cmd: vk::CommandBuffer, layout: vk::PipelineLayout, stages: vk::ShaderStageFlags, block: &[u32; N]) {
        call!(self.CmdPushConstants(cmd, layout, stages, 0, 4 * N as u32, block.as_ptr().cast()));
    }
    pub fn dispatch(&self, cmd: vk::CommandBuffer, [x, y]: [u32; 2]) {
        call!(self.CmdDispatch(cmd, x, y, 1));
    }
    pub fn begin_rendering(&self, cmd: vk::CommandBuffer, info: &vk::RenderingInfo) {
        call!(self.CmdBeginRendering(cmd, info));
    }
    pub fn finish_rendering(&self, cmd: vk::CommandBuffer) {
        call!(self.CmdEndRendering(cmd));
    }
    pub fn viewport(&self, cmd: vk::CommandBuffer, viewport: &vk::Viewport, scissor: &vk::Rect2D) {
        call!(self.CmdSetViewport(cmd, 0, 1, viewport));
        call!(self.CmdSetScissor(cmd, 0, 1, scissor));
    }
    pub fn draw(&self, cmd: vk::CommandBuffer, vertices: u32) {
        call!(self.CmdDraw(cmd, vertices, 1, 0, 0));
    }
    /// From a place of one to a place of the other.
    pub fn copy_buffer(&self, cmd: vk::CommandBuffer, from: (vk::Buffer, u64), to: (vk::Buffer, u64), bytes: u64) {
        let region = vk::BufferCopy { src_offset: from.1, dst_offset: to.1, size: bytes };
        call!(self.CmdCopyBuffer(cmd, from.0, to.0, 1, &region));
    }
    /// The whole of one image over the whole of the other, both in the GENERAL layout.
    pub fn stretch(&self, cmd: vk::CommandBuffer, from: (vk::Image, [u32; 2]), to: (vk::Image, [u32; 2])) {
        let corners = |[w, h]: [u32; 2]| [vk::Offset3D::default(), vk::Offset3D { x: w as i32, y: h as i32, z: 1 }];
        let region = vk::ImageBlit { src_subresource: COLOR_LAYER, src_offsets: corners(from.1), dst_subresource: COLOR_LAYER, dst_offsets: corners(to.1) };
        let general = vk::ImageLayout::GENERAL;
        call!(self.CmdBlitImage(cmd, from.0, general, to.0, general, 1, &region, vk::Filter::LINEAR));
    }
    /// The whole image into a buffer, for the CPU.
    pub fn read_image(&self, cmd: vk::CommandBuffer, image: vk::Image, layout: vk::ImageLayout, [width, height]: [u32; 2], to: &Buffer) {
        let region = vk::BufferImageCopy { image_subresource: COLOR_LAYER, image_extent: vk::Extent3D { width, height, depth: 1 }, ..Default::default() };
        call!(self.CmdCopyImageToBuffer(cmd, image, layout, to.handle, 1, &region));
        self.barrier((vk::PipelineStageFlags2::COPY, vk::AccessFlags2::TRANSFER_WRITE), (vk::PipelineStageFlags2::HOST, vk::AccessFlags2::HOST_READ));
    }
    pub fn timestamp(&self, cmd: vk::CommandBuffer, stage: vk::PipelineStageFlags2, pool: vk::QueryPool, at: u32) {
        call!(self.CmdWriteTimestamp2(cmd, stage, pool, at));
    }
}
