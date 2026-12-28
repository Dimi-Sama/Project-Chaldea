//! The names of `src/core/{portable,formats,graphics}.h` and of `backend.h`.
//!
//! What every device and stream function asks of its caller: a device or stream that was made here and is not closed yet,
//! or null, which is refused; pointers that are null, which is refused too, or good for what the header says of them.
use super::{
    AddressInfo, Answer, BufferInfo, Device, FrameStats, INVALID, MAX_SIDE, ResourceStats, USAGES, View,
    backend::{Backend, BufferDesc, InputSink, Ops, PointerSink, SamplerDesc, fgo_backend_create},
    describes_a_device, formats, image, shared,
    stream::{Args, Stats, Stream},
};
use crate::{
    devices::Image,
    engine::{DeviceDesc, Diagnostics, Draw, Pass, Surface, Temporal, TextureDesc},
};
use std::{
    ffi::{CStr, c_char, c_void},
    ptr, slice,
};

fn status(answer: Answer) -> u32 {
    answer.err().unwrap_or(0)
}
/// Writes the value, or nothing.
///
/// # Safety
/// `out` is null or has room for one.
unsafe fn give<T>(out: *mut T, value: Answer<T>) -> u32 {
    match value {
        // SAFETY: the caller's room.
        Ok(v) if !out.is_null() => unsafe { out.write(v) },
        Ok(_) => return INVALID,
        Err(e) => return e,
    }
    0
}
/// The device, on the thread that may use it.
///
/// # Safety
/// A live device or null.
unsafe fn owned<'a>(d: *const Device) -> Answer<&'a Device> {
    // SAFETY: the caller's device; it is only ever used through shared references.
    unsafe { d.as_ref() }.filter(|d| d.backend.owned()).ok_or(INVALID)
}
/// # Safety
/// The callback accepts `user` and a text.
unsafe fn log(d: Diagnostics, severity: u32, message: &CStr) {
    if let Some(write) = d.write {
        // SAFETY: the callback that came with `user`.
        unsafe { write(d.user, severity, message.as_ptr()) }
    }
}
/// The picture of a finished frame, for whoever made the device.
pub(super) fn captured(desc: &DeviceDesc, frame: u64, rgba: &[u8]) {
    if let Some(give) = desc.capture {
        // SAFETY: `fgo_device_from_backend` requires a callback that accepts this user pointer.
        unsafe { give(desc.capture_user, frame, rgba.as_ptr(), rgba.len() as u64) }
    }
}

/* portable.h */
/// # Safety
/// The callback accepts `user` and the message, which ends with a NUL.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_log(d: Diagnostics, severity: u32, message: *const c_char) {
    if let Some(write) = d.write {
        // SAFETY: the caller's callback and message.
        unsafe { write(d.user, severity, message) }
    }
}
/// # Safety
/// An image or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_validate_image(image: *const Image) -> u32 {
    // SAFETY: the caller's image.
    if unsafe { image.as_ref() }.is_some_and(Image::valid) { 0 } else { INVALID }
}
/// # Safety
/// A path ending with a NUL and width by height RGBA pixels, or nulls.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_write_ppm(path: *const c_char, width: u32, height: u32, rgba: *const u8) -> u32 {
    let Some(bytes) = (u64::from(width) * u64::from(height)).checked_mul(4) else {
        return INVALID;
    };
    if path.is_null() || !(Image { width, height, rgba, byte_count: bytes }).valid() {
        return INVALID;
    }
    // SAFETY: the caller's text and pixels, both there.
    let (path, rgba) = unsafe { (CStr::from_ptr(path), slice::from_raw_parts(rgba, bytes as usize)) };
    status(image::write_ppm(path.to_bytes(), width, height, rgba))
}

/* formats.h */
#[unsafe(no_mangle)]
pub extern "C" fn fgo_observed_format_count(table: u32) -> u32 {
    formats::table(table).len() as u32
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_observed_format_info(table: u32, id: u32) -> *const formats::Observed {
    formats::table(table).get(id as usize).map_or(ptr::null(), ptr::from_ref)
}
/// # Safety
/// `portable` is null or has room for a number.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_map_observed_format(table: u32, id: u32, portable: *mut u32) -> u32 {
    if portable.is_null() {
        return INVALID;
    }
    // SAFETY: the caller's room.
    unsafe { give(portable, formats::portable(table, id)) }
}

/* the frame time and the temporal upscaler */
#[unsafe(no_mangle)]
pub extern "C" fn fgo_gpu_frame_publish(busy_ms: f32, span_ms: f32) {
    shared::publish_gpu_frame(busy_ms, span_ms);
}
/// # Safety
/// Each pointer is null or has room for a number.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_gpu_frame_latest(busy_ms: *mut f32, span_ms: *mut f32) -> u64 {
    let (number, busy, span) = shared::latest_gpu_frame();
    // SAFETY: the caller's room.
    unsafe {
        give(busy_ms, Ok(busy));
        give(span_ms, Ok(span));
    }
    number
}
/// # Safety
/// A status or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_temporal_publish(s: *const Temporal) {
    // SAFETY: the caller's status.
    if let Some(s) = unsafe { s.as_ref() } {
        shared::publish_temporal(s);
    }
}
/// # Safety
/// `out` is null or has room for a status.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_temporal_latest(out: *mut Temporal) {
    // SAFETY: the caller's room.
    unsafe { give(out, Ok(shared::latest_temporal())) };
}
#[unsafe(no_mangle)]
pub extern "C" fn fgo_temporal_request_set(upscaler: u32, quality: u32, sharpness: u32) {
    shared::request_temporal(upscaler, quality, sharpness);
}
/// # Safety
/// `out` is null or has room for a request.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_temporal_request_latest(out: *mut shared::Request) {
    // SAFETY: the caller's room.
    unsafe { give(out, Ok(shared::latest_request())) };
}

/* the device */
/// # Safety
/// As in `backend.h`: the functions accept `backend`, the capture and log callbacks their users, until the device is
/// destroyed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_from_backend(desc: *const DeviceDesc, backend: *mut c_void, ops: Ops, out: *mut *mut Device) -> u32 {
    if out.is_null() {
        return INVALID;
    }
    // SAFETY: the caller's room, description and functions.
    unsafe {
        out.write(ptr::null_mut());
        let Some(desc) = desc.as_ref() else {
            return INVALID;
        };
        let made = Backend::new(ops, backend).and_then(|b| Device::new(*desc, b));
        give(out, made.map(|d| Box::into_raw(Box::new(d))))
    }
}
/// # Safety
/// As in `graphics.h`: callbacks that accept their users until the device is destroyed.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_create(kind: u32, desc: *const DeviceDesc, out: *mut *mut Device) -> u32 {
    // SAFETY: the caller's description and room; a renderer follows `backend.h`.
    unsafe {
        let Some(d) = desc.as_ref().filter(|_| !out.is_null()) else {
            return INVALID;
        };
        out.write(ptr::null_mut());
        if !describes_a_device(d) {
            return INVALID;
        }
        let (mut backend, mut ops) = (ptr::null_mut(), Ops::NONE);
        let made = fgo_backend_create(kind, desc, &mut backend, &mut ops);
        if made != 0 {
            return made;
        }
        let made = fgo_device_from_backend(desc, backend, ops, out);
        if let (true, Some(destroy)) = (made != 0, ops.destroy) {
            destroy(backend);
        }
        made
    }
}
/// # Safety
/// See the top of this file; the device is gone unless its log says that it stays.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_destroy(d: *mut Device) {
    // SAFETY: the caller's device, made by `Box::into_raw`; nothing uses it after this.
    unsafe {
        let Ok(device) = owned(d) else { return };
        if device.stream_open.get() {
            return log(device.desc.diagnostics, 2, c"device retained until guest stream ownership closes");
        }
        if device.read_by_the_game() {
            return log(device.desc.diagnostics, 2, c"device retained until private native buffer reads complete");
        }
        device.close();
        drop(Box::from_raw(d));
    }
}

/// The functions that only pass numbers to a method of the owned device.
macro_rules! device_functions {
    ($($name:ident($($a:ident: $t:ty),*) $(if $ok:expr)? => |$d:ident| $do:expr;)*) => {$(
        /// # Safety
        /// See the top of this file.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(d: *mut Device $(, $a: $t)*) -> u32 {
            // SAFETY: the caller's device.
            match unsafe { owned(d) } {
                Ok($d) $(if $ok)? => status($do),
                _ => INVALID,
            }
        }
    )*};
}
device_functions! {
    fgo_surface_post_key(code: u32, down: u32) if down <= 1 => |d| d.backend.post_key(code, down);
    fgo_surface_window_mode(mode: u32) if mode <= 2 => |d| d.backend.window_mode(mode);
    fgo_surface_activate() => |d| d.backend.activate();
    fgo_buffer_set_resident(id: u32, access: u32) if access <= 3 => |d| d.set_resident(id, access);
    fgo_buffer_gpu_read_begin(id: u32) => |d| d.begin_gpu_read(id);
    fgo_buffer_gpu_read_end(id: u32) => |d| d.end_gpu_read(id);
    fgo_buffer_unmap(id: u32) => |d| d.unmap(id);
    fgo_buffer_flush(id: u32, offset: u64, bytes: u64) => |d| d.flush_buffer(id, offset, bytes);
    fgo_buffer_copy(from: u32, from_offset: u64, to: u32, to_offset: u64, bytes: u64) => |d| d.copy((from, from_offset), (to, to_offset), bytes);
    fgo_buffer_frame_reference(id: u32) => |d| d.reference_buffer(id);
    fgo_frame_begin() => |d| d.begin();
    fgo_frame_flush() => |d| d.flush();
    fgo_frame_end() => |d| d.end();
    fgo_frame_cancel() => |d| d.cancel();
    fgo_device_drain() => |d| d.drain();
}
/// The functions that fill a structure.
macro_rules! device_answers {
    ($($name:ident($($a:ident: $t:ty),*) -> $out:ty => |$d:ident| $do:expr;)*) => {$(
        /// # Safety
        /// See the top of this file.
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $name(d: *mut Device $(, $a: $t)*, out: *mut $out) -> u32 {
            // SAFETY: the caller's device and room.
            match unsafe { owned(d) } {
                Ok($d) if !out.is_null() => unsafe { give(out, $do) },
                _ => INVALID,
            }
        }
    )*};
}
device_answers! {
    fgo_device_surface_info() -> Surface => |d| d.surface(false);
    fgo_device_surface_pump() -> Surface => |d| d.surface(true);
    fgo_buffer_address(id: u32) -> AddressInfo => |d| d.address(id);
    fgo_buffer_get_info(id: u32) -> BufferInfo => |d| d.buffer_info(id);
    fgo_address_resolve(address: u64, bytes: u64) -> View => |d| if address == 0 || bytes == 0 { Err(INVALID) } else { d.resolve(address, bytes) };
    fgo_frame_allocate(arena: u32, bytes: u64, alignment: u64) -> View => |d| d.allocate(arena, bytes, alignment);
}

/// # Safety
/// See the top of this file; the sink accepts `user` until it is replaced.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_surface_set_pointer_sink(d: *mut Device, sink: PointerSink, user: *mut c_void) -> u32 {
    // SAFETY: the caller's device and sink.
    unsafe { status(owned(d).and_then(|d| d.backend.pointer_sink(sink, user))) }
}
/// # Safety
/// See the top of this file; the sink accepts `user` until it is replaced.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_surface_set_input_sink(d: *mut Device, sink: InputSink, user: *mut c_void) -> u32 {
    // SAFETY: the caller's device and sink.
    unsafe { status(owned(d).and_then(|d| d.backend.input_sink(sink, user))) }
}
/// Not an owner's call here: the renderer checks its thread itself, without waiting for the stream.
///
/// # Safety
/// See the top of this file; the frame's pixels live until the next call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_surface_overlay(d: *mut Device, frame: *const c_void, target: *mut c_void) -> u32 {
    const LAYERS: u32 = 4;
    // SAFETY: the caller's device and frame, which starts with its number of layers.
    unsafe {
        match d.as_ref() {
            Some(d) if frame.is_null() || frame.cast::<u32>().read() <= LAYERS => status(d.backend.overlay(frame, target)),
            _ => INVALID,
        }
    }
}
/// The renderer's own pointer, for what lives beside it.
///
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_backend(d: *mut Device) -> *mut c_void {
    // SAFETY: the caller's device.
    unsafe { owned(d) }.map_or(ptr::null_mut(), |d| d.backend.me)
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_payload(d: *mut Device, id: u32, kind: u32) -> *mut c_void {
    // SAFETY: the caller's device.
    unsafe { owned(d) }.ok().and_then(|d| d.payload(id, kind)).unwrap_or(ptr::null_mut())
}
/// From any thread that has a reference.
///
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_resource_retain(d: *mut Device, id: u32) -> u32 {
    // SAFETY: the caller's device; only its atomics are used.
    status(unsafe { d.as_ref() }.ok_or(INVALID).and_then(|d| d.retain(id)))
}
/// From any thread that has a reference.
///
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_resource_release(d: *mut Device, id: u32) -> u32 {
    // SAFETY: the caller's device; only its atomics are used.
    status(unsafe { d.as_ref() }.ok_or(INVALID).and_then(|d| d.release(id)))
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_stats(d: *mut Device, out: *mut FrameStats) {
    // SAFETY: the caller's device and room.
    unsafe { give(out, owned(d).map(|d| d.stats.get())) };
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_resource_stats(d: *mut Device, out: *mut ResourceStats) {
    // SAFETY: the caller's device and room.
    unsafe { give(out, owned(d).map(Device::stats)) };
}

/// A creation: 0 in `out` once the request makes sense, then the new number.
///
/// # Safety
/// The room and the description are the caller's, or null.
unsafe fn create<D>(d: *mut Device, desc: *const D, out: *mut u32, sensible: impl Fn(&D) -> bool, make: impl Fn(&Device, &D) -> Answer<u32>) -> u32 {
    // SAFETY: the caller's pointers.
    unsafe {
        match (owned(d), desc.as_ref()) {
            (Ok(d), Some(desc)) if !out.is_null() && sensible(desc) => {
                out.write(0);
                give(out, make(d, desc))
            }
            _ => INVALID,
        }
    }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_texture_create(d: *mut Device, desc: *const TextureDesc, out: *mut u32) -> u32 {
    let side = |n: u32| n != 0 && n <= MAX_SIDE;
    // SAFETY: the caller's pointers.
    unsafe { create(d, desc, out, |t| side(t.width) && side(t.height), Device::texture) }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_sampler_create(d: *mut Device, desc: *const SamplerDesc, out: *mut u32) -> u32 {
    const CLAMP: u32 = 1;
    // SAFETY: the caller's pointers.
    unsafe { create(d, desc, out, |s| s.wrap == CLAMP && matches!(s.filter, 1 | 2), Device::sampler) }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_buffer_create(d: *mut Device, desc: *const BufferDesc, out: *mut u32) -> u32 {
    let sensible = |b: &BufferDesc| b.bytes != 0 && b.usage != 0 && b.usage & !USAGES == 0 && b.cpu_visible <= 1;
    // SAFETY: the caller's pointers.
    unsafe { create(d, desc, out, sensible, Device::buffer) }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_texture_sampler_create(d: *mut Device, texture: u32, sampler: u32, out: *mut u32) -> u32 {
    // SAFETY: the caller's device and room.
    unsafe {
        match owned(d) {
            Ok(d) if !out.is_null() && d.get(texture, super::TEXTURE).is_ok() && d.get(sampler, super::SAMPLER).is_ok() => {
                out.write(0);
                give(out, d.binding(texture, sampler))
            }
            _ => INVALID,
        }
    }
}

/// # Safety
/// As for `fgo_buffer_map`.
unsafe fn map(d: *mut Device, id: u32, offset: u64, bytes: u64, out: *mut *mut c_void, persistent: bool) -> u32 {
    // SAFETY: the caller's device and room.
    unsafe {
        match owned(d) {
            Ok(d) if !out.is_null() => {
                out.write(ptr::null_mut());
                give(out, d.map(id, offset, bytes, persistent))
            }
            _ => INVALID,
        }
    }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_buffer_map(d: *mut Device, id: u32, offset: u64, bytes: u64, out: *mut *mut c_void) -> u32 {
    // SAFETY: the caller's pointers.
    unsafe { map(d, id, offset, bytes, out, false) }
}
/// # Safety
/// See the top of this file; the caller waits for the GPU itself before it changes what the GPU reads.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_buffer_map_persistent_write(d: *mut Device, id: u32, offset: u64, bytes: u64, out: *mut *mut c_void) -> u32 {
    // SAFETY: the caller's pointers.
    unsafe { map(d, id, offset, bytes, out, true) }
}
/// # Safety
/// See the top of this file; `out` has room for `bytes`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_buffer_read(d: *mut Device, id: u32, offset: u64, out: *mut c_void, bytes: u64) -> u32 {
    // SAFETY: the caller's device and room.
    unsafe {
        match owned(d) {
            Ok(d) if !out.is_null() => status(d.readable(id, offset, bytes).and_then(|from| d.backend.read(from, offset, out, bytes))),
            _ => INVALID,
        }
    }
}
/// # Safety
/// See the top of this file; `data` holds `bytes`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_buffer_write(d: *mut Device, id: u32, offset: u64, data: *const c_void, bytes: u64) -> u32 {
    // SAFETY: the caller's device and data.
    unsafe {
        match owned(d) {
            Ok(d) if !data.is_null() => status(d.writable(id, offset, bytes).and_then(|to| d.backend.write(to, offset, data, bytes))),
            _ => INVALID,
        }
    }
}

/* the owned frames */
/// # Safety
/// See the top of this file; `data` holds `bytes`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frame_write(d: *mut Device, view: *const View, data: *const c_void, bytes: u64) -> u32 {
    // SAFETY: the caller's device, view and data; the data is read once its size is known to be right.
    unsafe {
        match (owned(d), view.as_ref()) {
            (Ok(d), Some(view)) if !data.is_null() => {
                status(d.write_place(view, bytes).map(|place| d.write(place, slice::from_raw_parts(data.cast(), bytes as usize))))
            }
            _ => INVALID,
        }
    }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_pass_begin(d: *mut Device, pass: *const Pass) -> u32 {
    // SAFETY: the caller's device and pass.
    unsafe { status(owned(d).and_then(|d| d.pass(pass.as_ref().ok_or(INVALID)?))) }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_draw_record(d: *mut Device, draw: *const Draw) -> u32 {
    // SAFETY: the caller's device and draw.
    unsafe { status(owned(d).and_then(|d| d.draw(draw.as_ref().ok_or(INVALID)?))) }
}

/* the game's command stream */
/// The stream's device, on the thread that may use both.
///
/// # Safety
/// A live stream or null.
unsafe fn streaming<'a>(s: *const Stream) -> Answer<(&'a Stream, &'a Device)> {
    // SAFETY: the caller's stream, whose device outlives it.
    unsafe {
        let s = s.as_ref().ok_or(INVALID)?;
        Ok((s, owned(s.device)?))
    }
}
/// # Safety
/// See the top of this file; texts end with a NUL, `captures` can be null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_device_stream_open(d: *mut Device, vocabulary: *const c_char, captures: *const c_char, out: *mut *mut Stream) -> u32 {
    // SAFETY: the caller's device, texts and room.
    unsafe {
        if !out.is_null() {
            out.write(ptr::null_mut());
        }
        match owned(d) {
            Ok(d) if !vocabulary.is_null() && !out.is_null() => match Stream::open(d, vocabulary, captures) {
                Ok((stream, made)) => {
                    out.write(Box::into_raw(stream));
                    status(made)
                }
                Err(e) => e,
            },
            _ => INVALID,
        }
    }
}
/// # Safety
/// See the top of this file; a command of the stream's vocabulary, with its arguments.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_stream_call(s: *mut Stream, name: *const c_char, args: *const Args, result: *mut u64) -> u32 {
    // SAFETY: the caller's stream, command and room.
    unsafe {
        let (Some(stream), Some(args), Some(result)) = (s.as_ref(), args.as_ref(), result.as_mut()) else {
            return INVALID;
        };
        if name.is_null() {
            return INVALID;
        }
        if stream.defer(name, args) {
            *result = 0;
            return 0;
        }
        status(streaming(s).and_then(|(s, _)| s.call(name, args, result)))
    }
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_stream_present(s: *mut Stream) -> u32 {
    // SAFETY: the caller's stream.
    status(unsafe { streaming(s) }.and_then(|(s, d)| s.present(d)))
}
/// # Safety
/// See the top of this file.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_stream_snapshot(s: *mut Stream, out: *mut Stats) -> u32 {
    // SAFETY: the caller's stream and room.
    unsafe { status(streaming(s).and_then(|(s, _)| s.stats(out.as_mut().ok_or(INVALID)?))) }
}
/// # Safety
/// See the top of this file; the stream is gone when this succeeds.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_stream_close(s: *mut Stream) -> u32 {
    // SAFETY: the caller's stream, made by `Box::into_raw`.
    unsafe {
        let closed = streaming(s).and_then(|(s, d)| s.close(d));
        if closed.is_ok() {
            drop(Box::from_raw(s));
        }
        status(closed)
    }
}
