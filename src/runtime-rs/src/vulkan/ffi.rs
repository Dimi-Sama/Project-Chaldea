//! The names `src/render/vulkan/vk_present_rust.cpp` calls. An object belongs to the C++ device, which gives it back to
//! its `_destroy` or `_stop` once; every call is on the device's thread, with a view of that device.
use super::{
    buffers::{self, GuestBuffer},
    device::{self, Opened, Opening},
    diagnostics,
    draws::{Bytes, Calls, Draws},
    frame,
    funcs::{Funcs, NAMES},
    gpu::{Allocation, Gpu, View},
    images::{self, SamplerState, Texture},
    instance::{self, Asked, Instance, Made},
    memory::{self, Driver, Memory, Need, Pool, Totals},
    objects::{self, Guest, Objects},
    overlay::{Content, Frame, Overlay},
    passes::Passes,
    programs::{self, Blend, Description, Place as UniformPlace, ProgramState, Programs, ShaderState, Work},
    recorder::{Foreign, Recorder, Submission},
    ring::{Host, Place, Ring},
    scaler::Scaler,
    state::{self, Handler},
    stream::{self, Counts, Execute, Queue, on_stream_thread},
    submit::{self, Submissions},
    swapchain::{self, Display},
};
use crate::{Status, engine::Diagnostics, graphics::stream::Args};
use ash::vk;
use std::{
    ffi::{CStr, c_char, c_int, c_void},
    ptr,
};

/// # Safety
/// Null or a C string.
unsafe fn text<'a>(s: *const c_char) -> Option<std::borrow::Cow<'a, str>> {
    // SAFETY: the caller's text.
    (!s.is_null()).then(|| unsafe { CStr::from_ptr(s) }.to_string_lossy())
}
/// The name at this place of the function table; null after the last.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_function_name(at: usize) -> *const c_char {
    NAMES.get(at).map_or(ptr::null(), |n| n.as_ptr())
}

/* memory */
/// `fgo_vk_memory_need`.
#[repr(C)]
pub struct MemoryNeed {
    bytes: u64,
    align: u64,
    kind: u32,
    images: u32,
    host: u32,
    address: u32,
}
/// The number of a memory type, or -1.
///
/// # Safety
/// The device's memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_type(
    memory: *const vk::PhysicalDeviceMemoryProperties,
    bits: u32,
    required: vk::MemoryPropertyFlags,
    preferred: vk::MemoryPropertyFlags,
) -> c_int {
    // SAFETY: the caller's.
    memory::kind(unsafe { &*memory }, bits, required, preferred).map_or(-1, |i| i as c_int)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_memory_new() -> *mut Memory {
    Box::into_raw(Box::default())
}
/// # Safety
/// The device with its memory; a type of it; room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_allocate(
    m: *mut Memory,
    funcs: *const Funcs,
    device: vk::Device,
    need: *const MemoryNeed,
    out: *mut Allocation,
) -> c_int {
    // SAFETY: the caller's.
    let (m, driver, n) = unsafe { (&mut *m, Driver { funcs: &*funcs, device }, &*need) };
    let pool = if n.images != 0 { Pool::Images } else { Pool::Buffers };
    let need = Need { pool, bytes: n.bytes, align: n.align, kind: n.kind, host: n.host != 0, address: n.address != 0 };
    let Some(part) = m.allocate(driver, need) else { return 0 };
    // SAFETY: the caller's.
    unsafe { out.write(Allocation::from(part)) }
    1
}
/// # Safety
/// An allocation of this memory, for the last time.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_free(m: *mut Memory, funcs: *const Funcs, device: vk::Device, a: *const Allocation) {
    // SAFETY: the caller's.
    unsafe { (*m).free(Driver { funcs: &*funcs, device }, (*a).number(), (*a).offset, (*a).bytes()) }
}
/// # Safety
/// An allocation of this memory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_has_address(m: *const Memory, a: *const Allocation) -> c_int {
    // SAFETY: the caller's.
    unsafe { (*m).has_address((*a).number()) }.into()
}
/// # Safety
/// The memory; room for the totals.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_totals(m: *const Memory, totals: *mut Totals) {
    // SAFETY: the caller's.
    unsafe { totals.write((*m).totals) }
}
/// The bytes that were still in use.
///
/// # Safety
/// The memory, for the last time: the GPU is done with all of it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_memory_destroy(m: *mut Memory, funcs: *const Funcs, device: vk::Device) -> u64 {
    // SAFETY: the caller's.
    unsafe { Box::from_raw(m).release(Driver { funcs: &*funcs, device }) }
}

/* ring */
/// # Safety
/// The device's ring and view.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_ring_start(ring: *mut Ring, v: *const View, preferred: vk::MemoryPropertyFlags) -> c_int {
    // SAFETY: the caller's.
    let (ring, gpu) = unsafe { (&mut *ring, Gpu::new(&*v)) };
    ring.start(&Host { gpu, submitted: 0, preferred }).is_ok().into()
}
/// # Safety
/// As above; the GPU is done with it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_ring_release(ring: *mut Ring, v: *const View) {
    // SAFETY: the caller's.
    unsafe { (*ring).release(&Gpu::new(&*v)) }
}
/// Room in the current chunk; 0 when there is none.
///
/// # Safety
/// The device's ring; room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_ring_take(ring: *mut Ring, bytes: u64, align: u64, serial: u64, out: *mut Place) -> c_int {
    // SAFETY: the caller's.
    let Some(place) = (unsafe { (*ring).take(bytes, align, serial) }) else { return 0 };
    // SAFETY: the caller's.
    unsafe { out.write(place) }
    1
}
/// # Safety
/// As above, with the device's view.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_ring_allocate(
    ring: *mut Ring,
    v: *const View,
    preferred: vk::MemoryPropertyFlags,
    submitted: u64,
    bytes: u64,
    align: u64,
    out: *mut Place,
) -> c_int {
    // SAFETY: the caller's.
    let (ring, gpu) = unsafe { (&mut *ring, Gpu::new(&*v)) };
    let Some(place) = ring.allocate(&Host { gpu, submitted, preferred }, bytes, align) else { return 0 };
    // SAFETY: the caller's.
    unsafe { out.write(place) }
    1
}

/* the device */
/// # Safety
/// The instance's functions and a surface of it; room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_device_open(o: *const Opening, instance: vk::Instance, out: *mut Opened) -> Status {
    // SAFETY: the caller's.
    match unsafe { &*o }.open(instance) {
        Ok(opened) => {
            // SAFETY: the caller's.
            unsafe { out.write(opened) }
            Status::Ok
        }
        Err(e) => e,
    }
}
/// The number of a memory type, or -1.
///
/// # Safety
/// The device's memory, and where to log.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_device_host_memory(memory: *const vk::PhysicalDeviceMemoryProperties, log: *const Diagnostics) -> c_int {
    // SAFETY: the caller's.
    let (memory, log) = unsafe { (&*memory, &*log) };
    device::host_memory(memory, log).map_or(-1, |i| i as c_int)
}

/* the instance */
/// # Safety
/// The device's table, which nothing uses yet, its log and its numbers, which outlive the instance; room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_instance_open(asked: *const Asked, out: *mut Made) -> Status {
    // SAFETY: the caller's.
    match unsafe { instance::open(&*asked) } {
        Ok(made) => {
            // SAFETY: the caller's.
            unsafe { out.write(made) }
            Status::Ok
        }
        Err(e) => e,
    }
}
/// The names, with commas: the layers loaded in this process, or the libraries that hook it. Good until `note_hooks`.
///
/// # Safety
/// The instance's.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_instance_libraries(i: *const Instance, hooks: c_int) -> *const c_char {
    // SAFETY: the caller's.
    let i = unsafe { &*i };
    if hooks != 0 { i.hooks.as_ptr() } else { i.layers.as_ptr() }
}
/// Not 0 when the libraries that hook this process changed.
///
/// # Safety
/// The instance's, and where to log.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_instance_note_hooks(i: *mut Instance, to: *const Diagnostics) -> c_int {
    // SAFETY: the caller's.
    unsafe { (*i).note_hooks(&*to) }.into()
}
/// # Safety
/// The instance with what belongs to it, for the last time; a surface of it or none.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_instance_close(i: *mut Instance, funcs: *const Funcs, to: *const Diagnostics, handle: vk::Instance, surface: vk::SurfaceKHR) {
    // SAFETY: the caller's.
    unsafe { Box::from_raw(i).close(&*funcs, &*to, handle, surface) }
}
/// Fills the table with the device's functions; the name, without `vk`, of the first it lacks, or null.
///
/// # Safety
/// The table, with the instance's functions, and a device of it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_device_functions(funcs: *mut Funcs, device: vk::Device) -> *const c_char {
    // SAFETY: the caller's.
    instance::device_functions(unsafe { &mut *funcs }, device).map_or(ptr::null(), CStr::as_ptr)
}
/// # Safety
/// An object of the device, and a C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_name_object(
    funcs: *const Funcs,
    instance: vk::Instance,
    device: vk::Device,
    kind: vk::ObjectType,
    object: u64,
    name: *const c_char,
) {
    // SAFETY: the caller's.
    unsafe { instance::name_object(&*funcs, instance, device, kind, object, CStr::from_ptr(name)) }
}

/* diagnostics */
/// # Safety
/// The device's table; five numbers each, for good.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_time_calls(funcs: *mut Funcs, times: *mut u64, calls: *mut u64) {
    // SAFETY: the caller's.
    unsafe { diagnostics::time_calls(&mut *funcs, times, calls) }
}
/// # Safety
/// The device's table.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_track_objects(funcs: *mut Funcs) {
    // SAFETY: the caller's.
    diagnostics::track_objects(unsafe { &mut *funcs });
}
/// # Safety
/// Where to log.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_report_objects(to: *const Diagnostics) {
    // SAFETY: the caller's.
    diagnostics::report_objects(unsafe { &*to });
}
/// # Safety
/// The device of this table, for the last time; the place for a dump, or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_device_destroy(funcs: *const Funcs, device: vk::Device, dump: *const c_char) {
    // SAFETY: the caller's.
    unsafe { diagnostics::destroy_device(&*funcs, device, (!dump.is_null()).then(|| CStr::from_ptr(dump))) }
}

/* the game's images */
/// The format of an OpenGL internal format: `UNDEFINED` when there is none. `parts`: depth, stencil, compressed, 4 bits.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_format(internal: u32, parts: &mut [bool; 4]) -> vk::Format {
    let Some(kind) = images::kind(internal) else { return vk::Format::UNDEFINED };
    *parts = [kind.depth, kind.stencil, kind.compressed, internal == images::RGBA4];
    kind.format
}
/// # Safety
/// The view of a live executor, on its thread; one of its textures or null; the game's pixels are there.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_image_upload(e: &images::View, t: *const Texture, texels: &images::Texels) -> Status {
    // SAFETY: the caller's.
    unsafe { images::Executor::new(e).upload(t, texels) }.into()
}

/* the game's textures, samplers and handles */
/// # Safety
/// The view of a live executor, on its thread; it has no objects yet.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_objects_init(e: &images::View, width: u32, height: u32) -> bool {
    // SAFETY: the caller's.
    unsafe { Guest::init(e, [width, height]) }
}
/// # Safety
/// The view of a live executor, on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_objects_shutdown(e: &images::View) {
    // SAFETY: the caller's.
    unsafe { Guest::shutdown(e) }
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_texture(o: &Objects, name: u32) -> *mut Texture {
    o.address(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_texture_create(o: &Objects, name: u32, target: u32) -> *mut Texture {
    o.create(name, target);
    o.address(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_sampler(o: &Objects, name: u32) -> *mut SamplerState {
    o.sampler(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_sampler_create(o: &Objects, name: u32) {
    o.create_sampler(name);
}
/// False: past the last one.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_handle_at(o: &Objects, handle: u64, out: &mut objects::Handle) -> bool {
    o.handle(handle).map(|h| *out = h).is_some()
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_handle_count(o: &Objects) -> u64 {
    o.handles() as u64
}
/// One function of `Guest` or `Work` each.
macro_rules! guest {
    ($guest:ident: $($name:ident($($arg:ident: $kind:ty),*) $(-> $out:ty)? = |$g:ident| $do:expr;)*) => {$(
        /// # Safety
        /// The view of a live executor, on its thread, with its objects and programs; those of them that are not deleted.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(e: &images::View, $($arg: $kind),*) $(-> $out)? {
            // SAFETY: the caller's.
            unsafe {
                let $g = $guest::new(e);
                $do
            }
        }
    )*};
}
guest! { Guest:
    fgo_vk_texture_delete(name: u32) -> bool = |g| g.delete(name);
    fgo_vk_texture_storage(t: *mut Texture, levels: u32, internal: u32, size: &[u32; 3]) -> Status = |g| g.storage(t, levels, internal, *size).into();
    fgo_vk_texture_show(name: u32, target: u32, of: u32, internal: u32, levels: &[u32; 2], layers: &[u32; 2]) -> Status
        = |g| g.show(name, target, of, internal, *levels, *layers).into();
    fgo_vk_texture_view(t: *mut Texture, part: &images::Part) -> vk::ImageView = |g| g.view(t, *part);
    fgo_vk_texture_sampled_view(t: *mut Texture) -> vk::ImageView = |g| g.sampled_view(t);
    fgo_vk_texture_forget_view(t: *mut Texture) = |g| g.forget_view(t);
    fgo_vk_texture_texels(t: *mut Texture, buffer: vk::Buffer, bytes: u64, generation: u64) -> vk::BufferView = |g| g.texels(t, buffer, bytes, generation);
    fgo_vk_texture_drop_texels(t: *mut Texture) = |g| g.drop_texels(t);
    fgo_vk_texture_stand_in(dim: u32, array: bool, shadow: bool, base: u32) -> *mut Texture = |g| g.stand_in(dim, array, shadow, base);
    fgo_vk_sampler_delete(name: u32) -> bool = |g| g.delete_sampler(name);
    fgo_vk_sampler_for(state: &SamplerState, whole: bool) -> vk::Sampler = |g| g.sampler_for(state, whole);
    fgo_vk_handle(texture: u32, sampler: u32) -> u64 = |g| g.handle(texture, sampler);
    fgo_vk_handle_resident(handle: u64, resident: bool) -> Status = |g| g.set_resident(handle, resident).into();
}

/* the game's shaders and programs */
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_shader(p: &Programs, name: u32) -> *mut ShaderState {
    p.shader(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_shader_create(p: &Programs, name: u32, kind: u32) -> *mut ShaderState {
    p.create_shader(name, kind);
    p.shader(name)
}
/// # Safety
/// A shader that lives, on its thread, and a text.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_shader_source(s: *mut ShaderState, text: *const u8, bytes: usize) {
    // SAFETY: the caller's.
    unsafe { programs::set_source(s, if bytes == 0 { &[] } else { std::slice::from_raw_parts(text, bytes) }) }
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_shader_delete(p: &Programs, name: u32) -> bool {
    p.delete_shader(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_program(p: &Programs, name: u32) -> *mut ProgramState {
    p.program(name)
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_program_create(p: &Programs, name: u32) -> *mut ProgramState {
    p.create(name);
    p.program(name)
}
/// # Safety
/// Room for `room` of them.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_program_list(p: &Programs, out: *mut *mut ProgramState, room: usize) -> usize {
    // SAFETY: the caller's.
    p.list(if room == 0 { &mut [] } else { unsafe { std::slice::from_raw_parts_mut(out, room) } })
}
/// # Safety
/// Here and below, a program that lives, on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_program_attach(p: &Programs, program: *mut ProgramState, shader: u32) -> bool {
    // SAFETY: the caller's.
    unsafe { p.attach(program, shader) }
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_program_detach(program: *mut ProgramState, shader: u32) {
    // SAFETY: the caller's.
    unsafe { programs::detach(program, shader) }
}
/// # Safety
/// As above, and a C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_uniform_location(program: *const ProgramState, name: *const c_char) -> i32 {
    // SAFETY: the caller's.
    unsafe { text(name).map_or(-1, |name| programs::uniform_location(program, &name)) }
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_uniform_place(program: *const ProgramState, name: *const c_char, out: &mut UniformPlace, count: &mut u32) -> bool {
    // SAFETY: the caller's.
    let place = unsafe { text(name).and_then(|name| programs::uniform_place(program, &name)) };
    place.map(|place| (*out, *count) = place).is_some()
}
/// False: no uniform is there.
///
/// # Safety
/// As above; `data` has `count` times `components` values.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_uniform_set(program: *mut ProgramState, location: u32, count: u32, components: u32, base: u32, data: *const u8) -> bool {
    // SAFETY: the caller's.
    unsafe { programs::set_uniform(program, location, count, components, base, data) }
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_blend_equation(b: &Blend, out: &mut vk::ColorBlendEquationEXT) {
    *out = b.equation();
}
/// # Safety
/// The view of a live executor, on its thread; it has no programs yet.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_programs_init(e: &images::View) {
    // SAFETY: the caller's.
    unsafe { Work::init(e) }
}
/// # Safety
/// The view of a live executor, on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_programs_shutdown(e: &images::View) {
    // SAFETY: the caller's.
    unsafe { Work::shutdown(e) }
}
guest! { Work:
    fgo_vk_shader_compile(s: *mut ShaderState) = |w| w.compile(s);
    fgo_vk_program_delete(name: u32) -> bool = |w| w.delete(name);
    fgo_vk_program_link(p: *mut ProgramState) = |w| w.link(p);
    fgo_vk_uniform_unknown(p: *const ProgramState, location: i32) = |w| w.unknown_uniform(p, location);
    fgo_vk_pipeline_get(p: *mut ProgramState, g: &Description) -> vk::Pipeline = |w| w.pipeline(p, g);
    fgo_vk_compute_pipeline_get(p: *mut ProgramState) -> vk::Pipeline = |w| w.compute_pipeline(p);
}

/* the commands that only change state */
/// Null: it is not one of these.
///
/// # Safety
/// A C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_command(name: *const c_char) -> Option<Handler> {
    // SAFETY: the caller's.
    unsafe { text(name) }.and_then(|name| state::command(&name))
}

/* the game's draws */
/// # Safety
/// As above, with one of its programs, which is about to be linked again or deleted.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_draws_forget(e: &images::View, p: *mut ProgramState, again: bool) {
    // SAFETY: the caller's.
    unsafe { Draws::forget(e, p, again) }
}
/// # Safety
/// Here and below: an open executor (`CallState`), on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_draw_arrays(e: *mut state::Shared, mode: u32, first: i32, count: u32, instances: u32) -> Status {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.arrays(mode, first, count, instances).into()
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_draw_failure(e: *mut state::Shared) -> Status {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.failure().into()
}
/// A buffer of the game's from this place on; false when there is none.
///
/// # Safety
/// As above, with room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_named(e: *mut state::Shared, name: u32, offset: u64, out: *mut Bytes) -> bool {
    // SAFETY: the caller's.
    unsafe { Calls::new(e).by_name(name, offset).map(|b| out.write(b)) }.is_some()
}
/// The same, by its address.
///
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_addressed(e: *mut state::Shared, address: u64, bytes: u64, out: *mut Bytes) -> bool {
    // SAFETY: the caller's.
    unsafe { Calls::new(e).by_address(address, bytes).map(|b| out.write(b)) }.is_some()
}

/* the passes */
/// What a framebuffer's draw buffers are, and how many; false when there is no such framebuffer.
///
/// # Safety
/// The view of an executor with passes, on its thread, and room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_framebuffer_colors(e: &images::View, name: u32, textures: &mut [u32; 8], count: &mut u32) -> bool {
    // SAFETY: the caller's.
    unsafe { Passes::of(e) }.colors(name).map(|c| (*textures, *count) = c).is_some()
}
/// # Safety
/// Here and below: an open executor (`CallState`), on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_pass_cmd(e: *mut state::Shared) -> vk::CommandBuffer {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.cmd()
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_pass_begin(e: *mut state::Shared) -> bool {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.begin()
}
/// The open pass ends, for the reason that is there.
///
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_pass_end(e: *mut state::Shared) {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.end_pass(None)
}

/* the frames */
/// Opens all of an executor; false: nothing is open.
///
/// # Safety
/// An executor (`CallState`) with its view and nothing else, on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frame_open(e: *mut state::Shared) -> bool {
    // SAFETY: the caller's.
    unsafe { frame::open(e) }
}
/// # Safety
/// Here and below: an open executor (`CallState`), on its thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frame_close(e: *mut state::Shared) {
    // SAFETY: the caller's.
    unsafe { frame::close(e) }
}
/// # Safety
/// As above; what the game gave with the command is there. A name is always the same command's.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frame_call(e: *mut state::Shared, name: *const c_char, a: Option<&Args>, r: Option<&mut u64>) -> Status {
    let (false, Some(a), Some(r)) = (name.is_null(), a, r) else { return Status::Invalid };
    // SAFETY: the caller's.
    unsafe { Calls::new(e).command_named(e, name, a, r) }
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frame_present(e: *mut state::Shared) -> Status {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.present().into()
}
/// # Safety
/// As above.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frames_completed(e: *mut state::Shared) -> u64 {
    // SAFETY: the caller's.
    unsafe { Calls::new(e) }.completed_presents()
}
/// # Safety
/// The view of an executor, on its thread; it is not used again.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_frame_forget(e: &images::View) {
    // SAFETY: the caller's.
    unsafe { frame::forget(e) }
}
/// # Safety
/// The view of an executor, on its thread, and two C strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_noted(e: &images::View, reason: *const c_char, text: *const c_char) {
    // SAFETY: the caller's.
    unsafe { images::Executor::new(e).note(CStr::from_ptr(reason), &CStr::from_ptr(text).to_string_lossy()) }
}
/// # Safety
/// As above, with one.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_mistaken(e: &images::View, what: *const c_char) -> Status {
    // SAFETY: the caller's.
    unsafe { images::Executor::new(e).mistake::<()>(CStr::from_ptr(what)) }.into()
}

/* the game's buffers */
/// `cpu` says whether the CPU sees it, in memory like `preferred` if there is some.
///
/// # Safety
/// The device's view; room for the buffer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_create(v: *const View, bytes: u64, cpu: c_int, preferred: vk::MemoryPropertyFlags, out: *mut GuestBuffer) -> Status {
    // SAFETY: the caller's.
    match GuestBuffer::new(&unsafe { Gpu::new(&*v) }, bytes, (cpu != 0).then_some(preferred)) {
        Ok(buffer) => {
            // SAFETY: the caller's.
            unsafe { out.write(buffer) }
            Status::Ok
        }
        Err(e) => e,
    }
}
/// # Safety
/// The device's view, a buffer of it; `from` has these bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_write(v: *const View, b: *mut GuestBuffer, offset: u64, from: *const u8, bytes: u64) -> Status {
    // SAFETY: the caller's.
    let (gpu, b) = unsafe { (Gpu::new(&*v), &mut *b) };
    if !b.holds(offset, bytes) {
        return Status::Invalid;
    }
    // SAFETY: the caller's, and checked above.
    unsafe { b.write(&gpu, offset, from, bytes) }.err().unwrap_or(Status::Ok)
}
/// # Safety
/// The device's view, a buffer of it; `to` has room for these bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_read(v: *const View, b: *const GuestBuffer, offset: u64, to: *mut u8, bytes: u64) -> Status {
    // SAFETY: the caller's.
    let (gpu, b) = unsafe { (Gpu::new(&*v), &*b) };
    if !b.holds(offset, bytes) {
        return Status::Invalid;
    }
    // SAFETY: the caller's, and checked above.
    unsafe { b.read(&gpu, offset, to, bytes) }.err().unwrap_or(Status::Ok)
}
/// # Safety
/// The device's view, two buffers of it or twice the same.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_copy(v: *const View, from: *mut GuestBuffer, at: u64, to: *mut GuestBuffer, to_at: u64, bytes: u64) -> Status {
    // SAFETY: the caller's; the bounds are checked first.
    unsafe {
        if !(*from).holds(at, bytes) || !(*to).holds(to_at, bytes) {
            return Status::Invalid;
        }
        buffers::copy(&Gpu::new(&*v), (from, at), (to, to_at), bytes).err().unwrap_or(Status::Ok)
    }
}
/// 0 when the driver has none.
///
/// # Safety
/// The device's view, a buffer of it.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_buffer_address(v: *const View, b: *mut GuestBuffer) -> u64 {
    // SAFETY: the caller's.
    unsafe { (*b).address(&Gpu::new(&*v)) }.unwrap_or(0)
}

/* submissions */
/// # Safety
/// The parts of a live device, on its thread; likewise below.
unsafe fn queue<'a>(v: *const submit::View) -> submit::Queue<'a> {
    // SAFETY: the caller's.
    unsafe { submit::Queue::new(&*v) }
}
/// # Safety
/// As `queue`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_poll(v: *const submit::View) {
    // SAFETY: the caller's; likewise below.
    unsafe { queue(v) }.poll();
}
/// # Safety
/// As `queue`; room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_wait(v: *const submit::View, serial: u64, timeout: u64, late: *mut c_int) -> Status {
    // SAFETY: the caller's.
    match unsafe { queue(v) }.wait(serial, timeout) {
        Ok(in_time) => {
            // SAFETY: the caller's.
            unsafe { late.write((!in_time).into()) }
            Status::Ok
        }
        Err(e) => e,
    }
}
/// Null when it cannot be opened.
///
/// # Safety
/// As `queue`; no command buffer is open.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_open(v: *const submit::View) -> vk::CommandBuffer {
    // SAFETY: the caller's.
    unsafe { queue(v) }.open().unwrap_or_default()
}
/// # Safety
/// As `queue`; a command buffer is open, outside a render pass.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_submit(v: *const submit::View, wait: vk::Semaphore, signal: vk::Semaphore) -> Status {
    // SAFETY: the caller's.
    unsafe { queue(v) }.submit(wait, signal).err().unwrap_or(Status::Ok)
}
/// # Safety
/// As `queue`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_collect(v: *const submit::View) {
    // SAFETY: the caller's.
    unsafe { queue(v) }.collect();
}
/// # Safety
/// The device's state; room for the sum.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_take(s: *mut Submissions, serial: u64, ns: *mut u64) -> u32 {
    // SAFETY: the caller's.
    unsafe {
        let (count, sum) = (*s).take(serial);
        ns.write(sum);
        count
    }
}
/// # Safety
/// As `queue`; `run` takes `user` once, on the device's thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_defer(v: *const submit::View, run: unsafe extern "C" fn(*mut c_void), user: *mut c_void) {
    // SAFETY: the caller's.
    unsafe { queue(v) }.defer(run, user);
}
/// # Safety
/// As `queue`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_deferred(v: *const submit::View) -> usize {
    // SAFETY: the caller's.
    unsafe { queue(v) }.deferred()
}
/// # Safety
/// As `queue`; the device is idle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_run_deferred(v: *const submit::View) {
    // SAFETY: the caller's.
    unsafe { queue(v) }.run_deferred();
}
/// # Safety
/// As `queue`, once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_start(v: *const submit::View) -> Status {
    // SAFETY: the caller's.
    unsafe { queue(v) }.start().err().unwrap_or(Status::Ok)
}
/// # Safety
/// As `queue`; the device is idle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_queue_release(v: *const submit::View) {
    // SAFETY: the caller's.
    unsafe { queue(v) }.release();
}

/* the window's pictures */
/// # Safety
/// The parts of a live device, on its thread; likewise below.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_display_create(v: *const swapchain::View) -> Status {
    // SAFETY: the caller's.
    unsafe { Display::new(&*v) }.create().err().unwrap_or(Status::Ok)
}
/// # Safety
/// As `fgo_vk_display_create`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_display_destroy(v: *const swapchain::View, shutdown: c_int) -> Status {
    // SAFETY: the caller's.
    unsafe { Display::new(&*v) }.destroy(shutdown != 0).err().unwrap_or(Status::Ok)
}
/// # Safety
/// As `fgo_vk_display_create`; an image of the device, room for the answer.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_display_present(v: *const swapchain::View, frame: *const swapchain::Frame, presented: *mut c_int) -> Status {
    // SAFETY: the caller's.
    match unsafe { Display::new(&*v).present(&*frame) } {
        Ok(shown) => {
            // SAFETY: the caller's.
            unsafe { presented.write(shown.into()) }
            Status::Ok
        }
        Err(e) => e,
    }
}

/* recorder */
/// # Safety
/// The device's function table, which nothing else uses during the call. Null: one is running already.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_start(table: *mut Funcs, inline: c_int) -> *mut Recorder {
    // SAFETY: the caller's table.
    Recorder::start(unsafe { &mut *table }, inline != 0).unwrap_or(ptr::null_mut())
}
/// Writes the commands and batches there were.
///
/// # Safety
/// The recorder, for the last time; the table it was started with; room for two numbers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_stop(r: *mut Recorder, table: *mut Funcs, counts: *mut [u64; 2]) {
    // SAFETY: as above.
    unsafe { counts.write(Box::from_raw(r).stop(&mut *table)) }
}
/// # Safety
/// A running recorder.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_flush(r: *mut Recorder) {
    // SAFETY: the caller's recorder; likewise below.
    unsafe { &mut *r }.flush();
}
/// # Safety
/// A running recorder.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_wait_submitted(r: *mut Recorder, serial: u64) {
    // SAFETY: the caller's.
    unsafe { &mut *r }.wait_submitted(serial);
}
/// # Safety
/// A running recorder.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_failure(r: *const Recorder) -> vk::Result {
    // SAFETY: the caller's.
    unsafe { &*r }.failure()
}
/// # Safety
/// A running recorder; a command buffer whose previous work is complete.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_begin(r: *mut Recorder, device: vk::Device, pool: vk::CommandPool, cmd: vk::CommandBuffer) {
    // SAFETY: the caller's.
    unsafe { &mut *r }.begin(device, pool, cmd);
}
/// # Safety
/// A running recorder, and the command buffer it has begun.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_submit(
    r: *mut Recorder,
    cmd: vk::CommandBuffer,
    serial: u64,
    queue: vk::Queue,
    timeline: vk::Semaphore,
    wait: vk::Semaphore,
    signal: vk::Semaphore,
) {
    // SAFETY: the caller's.
    unsafe { &mut *r }.submit(Submission { cmd, serial, queue, timeline, wait, signal });
}
/// # Safety
/// A running recorder; functions that take `user` on the recording thread, `drop` once and last.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_recorder_external(
    r: *mut Recorder,
    run: unsafe extern "C" fn(*mut c_void, vk::CommandBuffer, *const Funcs),
    drop: unsafe extern "C" fn(*mut c_void),
    user: *mut c_void,
) {
    // SAFETY: the caller's.
    unsafe { &mut *r }.foreign(Foreign { run, drop, user });
}

/* the game's stream on its own thread */
/// Null when there is no thread for it.
///
/// # Safety
/// `execute` takes `executor` on another thread, whenever commands are queued, until `fgo_vk_stream_stop`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_start(execute: Execute, executor: *mut c_void, bytes: u64, spins: u32) -> *mut Queue {
    // SAFETY: the caller's.
    unsafe { Queue::start(execute, executor, bytes, spins) }.map_or(ptr::null_mut(), |q| Box::into_raw(Box::new(q)))
}
/// # Safety
/// The queue, on the game's thread like every call but `fgo_vk_stream_on_thread`; a command whose name is a constant.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_defer(q: *mut Queue, name: *const c_char, args: *const Args) -> c_int {
    // SAFETY: the caller's; likewise below.
    unsafe { (*q).defer(name, &*args) }.into()
}
/// # Safety
/// The queue.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_drain(q: *mut Queue) {
    // SAFETY: the caller's.
    unsafe { &mut *q }.drain();
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_stream_on_thread() -> c_int {
    on_stream_thread().into()
}
/// How many arguments `fgo_vk_stream_lane` takes with this command: 4 or 8; 0: it does not take it.
///
/// # Safety
/// A C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_short(name: *const c_char) -> u32 {
    // SAFETY: the caller's.
    stream::short(unsafe { CStr::from_ptr(name) })
}
/// `Queue::lane`.
///
/// # Safety
/// The queue, on the game's thread; a command `fgo_vk_stream_short` knows, its name a constant, with its arguments.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_lane(q: *mut Queue, name: *const c_char, arguments: u32, a: u64, b: u64, c: u64, d: u64, others: *const u64) -> c_int {
    // SAFETY: the caller's.
    unsafe { (*q).lane(name, arguments, [a, b, c, d], others) }.into()
}
/// The end of an image of the game, once it is presented.
///
/// # Safety
/// The queue, drained, and its executor.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_presented(q: *mut Queue, e: *mut state::Shared) {
    // SAFETY: the caller's.
    unsafe { (*q).answers.image(Calls::new(e).answers().into_iter()) }
}
/// The status of the first queued command that failed, and its name; 0 when none did.
///
/// # Safety
/// The queue, drained; room for a name.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_failure(q: *const Queue, name: *mut *const c_char) -> u32 {
    // SAFETY: the caller's.
    let Some((status, failed)) = unsafe { &*q }.failure() else { return 0 };
    // SAFETY: the caller's.
    unsafe { name.write(failed) }
    status
}
/// # Safety
/// The queue, for the last time; room for the counts.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_stream_stop(q: *mut Queue, counts: *mut Counts) {
    // SAFETY: the caller's.
    unsafe { counts.write(Box::from_raw(q).stop()) }
}

/* overlay */
#[unsafe(no_mangle)]
pub extern "C" fn fgo_vk_overlay_new() -> *mut Overlay {
    Box::into_raw(Box::new(Overlay::new()))
}
/// # Safety
/// The overlay; null or a frame whose pixels stay until the next call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_set(o: *mut Overlay, frame: *const Frame) -> Status {
    // SAFETY: the caller's.
    if unsafe { (*o).set(frame.as_ref()) } { Status::Ok } else { Status::Invalid }
}
/// # Safety
/// The overlay and its device; the open command buffer and an image of the swapchain.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_draw(
    o: *mut Overlay,
    v: *const View,
    cmd: vk::CommandBuffer,
    image: vk::Image,
    x: i32,
    y: i32,
    w: u32,
    h: u32,
) -> c_int {
    // SAFETY: the caller's; likewise below.
    unsafe { (*o).draw(&Gpu::new(&*v), cmd, image, Content { x, y, w, h }) }.into()
}
/// # Safety
/// The overlay.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_wants_capture(o: *const Overlay, present: u64) -> c_int {
    // SAFETY: the caller's.
    unsafe { (*o).wants_capture(present) }.into()
}
/// # Safety
/// As `fgo_vk_overlay_draw`; the image is in this layout.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_capture(
    o: *mut Overlay,
    v: *const View,
    cmd: vk::CommandBuffer,
    image: vk::Image,
    layout: vk::ImageLayout,
    present: u64,
) -> vk::ImageLayout {
    // SAFETY: the caller's.
    unsafe { (*o).capture(&Gpu::new(&*v), cmd, image, layout, present) }
}
/// # Safety
/// The overlay and its device; null or a directory.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_after_present(o: *mut Overlay, v: *const View, dir: *const c_char) {
    // SAFETY: the caller's.
    unsafe { (*o).after_present(&Gpu::new(&*v), &text(dir).unwrap_or_default()) }
}
/// # Safety
/// The overlay and its device, which is done with the swapchain's images.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_swapchain_released(o: *mut Overlay, v: *const View) {
    // SAFETY: the caller's.
    unsafe { (*o).swapchain_released(&Gpu::new(&*v)) }
}
/// # Safety
/// The overlay, for the last time, and its device, which is idle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_overlay_destroy(o: *mut Overlay, v: *const View) {
    // SAFETY: the caller's.
    unsafe { Box::from_raw(o).destroy(&Gpu::new(&*v)) }
}

/* scaler */
/// Null when no setting asks for one.
///
/// # Safety
/// A device; null or the directories of the captures and of the FSR 1 headers this build knows.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_scaler_new(v: *const View, captures: *const c_char, fsr1: *const c_char) -> *mut Scaler {
    // SAFETY: the caller's; likewise below.
    let made = unsafe { Scaler::new(&Gpu::new(&*v), &text(captures).unwrap_or_default(), text(fsr1).as_deref()) };
    made.map_or(ptr::null_mut(), |s| Box::into_raw(Box::new(s)))
}
/// The scaled image, whose size is written to `size`; null: the frame can be presented as it is.
///
/// # Safety
/// The scaler and its device; the frame's image; `size` holds the frame's size.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_scaler_scale(
    s: *mut Scaler,
    v: *const View,
    frame: vk::Image,
    format: vk::Format,
    size: *mut [u32; 2],
    target_w: u32,
    target_h: u32,
) -> vk::Image {
    // SAFETY: the caller's.
    unsafe {
        let Some((image, scaled)) = (*s).scale(&Gpu::new(&*v), frame, format, *size, [target_w, target_h]) else { return vk::Image::null() };
        *size = scaled;
        image
    }
}
/// # Safety
/// The scaler and its device.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_scaler_after_submit(s: *mut Scaler, v: *const View) {
    // SAFETY: the caller's.
    unsafe { (*s).after_submit(&Gpu::new(&*v)) }
}
/// # Safety
/// The scaler, for the last time, and its device, which is idle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_vk_scaler_destroy(s: *mut Scaler, v: *const View) {
    // SAFETY: the caller's.
    unsafe { Box::from_raw(s).destroy(&Gpu::new(&*v)) }
}
