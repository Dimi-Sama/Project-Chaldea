//! `experiments/renderer-002/backend.h`: what a renderer gives the core, and the frame the core gives it back.
use super::{Answer, DRIVER_ERROR, Device, INVALID, UNAVAILABLE, answer, stream};
use crate::engine::{DeviceDesc, Draw, Pass, Surface, TextureDesc};
use std::{
    ffi::{c_char, c_int, c_void},
    ptr,
};

pub const MAX_PASSES: usize = 8;
pub const MAX_DRAWS: usize = 32;
pub const TEXTURE: u32 = 1;
pub const SAMPLER: u32 = 2;
pub const BINDING: u32 = 3;
pub const BUFFER: u32 = 4;
pub const READY: u32 = 0;
pub const PENDING: u32 = 1;

/// `fgo_buffer_desc`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct BufferDesc {
    pub bytes: u64,
    pub usage: u32,
    pub cpu_visible: u32,
}
/// `fgo_sampler_desc`.
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq)]
pub struct SamplerDesc {
    pub filter: u32,
    pub wrap: u32,
}
/// `fgo_backend_draw`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct BackendDraw {
    pub draw: Draw,
    pub texture: *mut c_void,
    pub sampler: *mut c_void,
}
/// `fgo_backend_pass`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct BackendPass {
    pub pass: Pass,
    pub target: *mut c_void,
    pub first_draw: u32,
    pub draw_count: u32,
}
/// `fgo_frame_packet`.
#[repr(C)]
pub struct Packet {
    pub slot: u32,
    pub pass_count: u32,
    pub draw_count: u32,
    pub frame: u64,
    pub passes: [BackendPass; MAX_PASSES],
    pub draws: [BackendDraw; MAX_DRAWS],
}
impl Packet {
    pub fn new(slot: u32, frame: u64) -> Self {
        let pass = BackendPass { pass: Pass::default(), target: ptr::null_mut(), first_draw: 0, draw_count: 0 };
        let draw = BackendDraw { draw: Draw::default(), texture: ptr::null_mut(), sampler: ptr::null_mut() };
        Self { slot, pass_count: 0, draw_count: 0, frame, passes: [pass; MAX_PASSES], draws: [draw; MAX_DRAWS] }
    }
}

type Me = *mut c_void;
type Asked<A> = Option<A>;
pub type PointerSink = Option<unsafe extern "C" fn(*mut c_void, *const crate::engine::Pointer)>;
pub type InputSink = Option<unsafe extern "C" fn(*mut c_void, *const crate::engine::HostEvent)>;
/// `fgo_semantic_ops`. Everything after `destroy` is optional.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Ops {
    pub owner_thread: Asked<unsafe extern "C" fn(Me) -> c_int>,
    pub yield_thread: Asked<unsafe extern "C" fn(Me)>,
    pub texture: Asked<unsafe extern "C" fn(Me, *const TextureDesc, *mut *mut c_void) -> u32>,
    pub sampler: Asked<unsafe extern "C" fn(Me, *const SamplerDesc, *mut *mut c_void) -> u32>,
    pub delete_resource: Asked<unsafe extern "C" fn(Me, u32, *mut c_void)>,
    pub upload: Asked<unsafe extern "C" fn(Me, u32, *const u8, u64, *const u8, u64) -> u32>,
    pub submit: Asked<unsafe extern "C" fn(Me, *const Packet) -> u32>,
    pub poll: Asked<unsafe extern "C" fn(Me, u32, *mut u32) -> u32>,
    pub capture: Asked<unsafe extern "C" fn(Me, u32, *mut u8, u64) -> u32>,
    pub wait_idle: Asked<unsafe extern "C" fn(Me) -> u32>,
    pub destroy: Asked<unsafe extern "C" fn(Me)>,
    pub surface_info: Asked<unsafe extern "C" fn(Me, *mut Surface) -> u32>,
    pub surface_pump: Asked<unsafe extern "C" fn(Me, *mut Surface) -> u32>,
    pub buffer: Asked<unsafe extern "C" fn(Me, *const BufferDesc, *mut *mut c_void) -> u32>,
    pub buffer_map: Asked<unsafe extern "C" fn(Me, *mut c_void, u64, u64, *mut *mut c_void) -> u32>,
    pub buffer_read: Asked<unsafe extern "C" fn(Me, *mut c_void, u64, *mut c_void, u64) -> u32>,
    pub buffer_write: Asked<unsafe extern "C" fn(Me, *mut c_void, u64, *const c_void, u64) -> u32>,
    pub buffer_flush: Asked<unsafe extern "C" fn(Me, *mut c_void, u64, u64) -> u32>,
    pub buffer_address: Asked<unsafe extern "C" fn(Me, *mut c_void, *mut u64) -> u32>,
    pub buffer_resident: Asked<unsafe extern "C" fn(Me, *mut c_void, u32) -> u32>,
    pub stream_open: Asked<unsafe extern "C" fn(Me, *mut Device, *const c_char, *const c_char, *mut stream::Ops, *mut Me) -> u32>,
    pub pointer_sink: Asked<unsafe extern "C" fn(Me, PointerSink, *mut c_void) -> u32>,
    pub buffer_copy: Asked<unsafe extern "C" fn(Me, *mut c_void, u64, *mut c_void, u64, u64) -> u32>,
    pub input_sink: Asked<unsafe extern "C" fn(Me, InputSink, *mut c_void) -> u32>,
    pub surface_activate: Asked<unsafe extern "C" fn(Me) -> u32>,
    pub post_key: Asked<unsafe extern "C" fn(Me, u32, u32) -> u32>,
    pub overlay: Asked<unsafe extern "C" fn(Me, *const c_void, *mut c_void) -> u32>,
    pub window_mode: Asked<unsafe extern "C" fn(Me, u32) -> u32>,
}
impl Ops {
    pub const NONE: Self = Self {
        owner_thread: None,
        yield_thread: None,
        texture: None,
        sampler: None,
        delete_resource: None,
        upload: None,
        submit: None,
        poll: None,
        capture: None,
        wait_idle: None,
        destroy: None,
        surface_info: None,
        surface_pump: None,
        buffer: None,
        buffer_map: None,
        buffer_read: None,
        buffer_write: None,
        buffer_flush: None,
        buffer_address: None,
        buffer_resident: None,
        stream_open: None,
        pointer_sink: None,
        buffer_copy: None,
        input_sink: None,
        surface_activate: None,
        post_key: None,
        overlay: None,
        window_mode: None,
    };
    /// A renderer without these cannot be used at all.
    fn complete(&self) -> bool {
        self.owner_thread.is_some()
            && self.yield_thread.is_some()
            && self.texture.is_some()
            && self.sampler.is_some()
            && self.delete_resource.is_some()
            && self.upload.is_some()
            && self.submit.is_some()
            && self.poll.is_some()
            && self.capture.is_some()
            && self.wait_idle.is_some()
            && self.destroy.is_some()
    }
}

/// A renderer: its functions and the pointer they take. What it lacks answers `UNAVAILABLE`.
pub struct Backend {
    ops: Ops,
    pub me: *mut c_void,
}
/* SAFETY of every call below: `Backend::new` requires functions that accept this `me`, and the references given to them
live for the call; payloads are ones the same renderer made and has not been asked to delete. */
macro_rules! ask {
    ($s:ident.$f:ident($($a:expr),*)) => {
        // SAFETY: as said above the macro.
        $s.ops.$f.map_or(Err(UNAVAILABLE), |f| answer(unsafe { f($s.me, $($a),*) }))
    };
}
impl Backend {
    /// # Safety
    /// The functions take `me`, and follow `backend.h`, until `destroy` was called.
    pub unsafe fn new(ops: Ops, me: *mut c_void) -> Answer<Self> {
        if ops.complete() { Ok(Self { ops, me }) } else { Err(INVALID) }
    }
    /// Whether this thread may use the device. A renderer with its own thread first finishes what it holds.
    pub fn owned(&self) -> bool {
        // SAFETY: as said above `ask`.
        self.ops.owner_thread.is_some_and(|f| unsafe { f(self.me) } != 0)
    }
    pub fn give_way(&self) {
        if let Some(f) = self.ops.yield_thread {
            // SAFETY: as said above `ask`.
            unsafe { f(self.me) }
        }
    }
    pub fn texture(&self, desc: &TextureDesc) -> Answer<*mut c_void> {
        let mut made = ptr::null_mut();
        ask!(self.texture(desc, &mut made)).map(|()| made)
    }
    pub fn sampler(&self, desc: &SamplerDesc) -> Answer<*mut c_void> {
        let mut made = ptr::null_mut();
        ask!(self.sampler(desc, &mut made)).map(|()| made)
    }
    pub fn delete(&self, kind: u32, payload: *mut c_void) {
        if let Some(f) = self.ops.delete_resource {
            // SAFETY: as said above `ask`; the core forgets the payload with this call.
            unsafe { f(self.me, kind, payload) }
        }
    }
    pub fn upload(&self, slot: u32, vertex: &[u8], uniform: &[u8]) -> Answer {
        ask!(self.upload(slot, vertex.as_ptr(), vertex.len() as u64, uniform.as_ptr(), uniform.len() as u64))
    }
    pub fn submit(&self, packet: &Packet) -> Answer {
        ask!(self.submit(packet))
    }
    /// Whether the slot's frame is complete.
    pub fn poll(&self, slot: u32) -> Answer<bool> {
        let mut result = PENDING;
        ask!(self.poll(slot, &mut result))?;
        match result {
            READY => Ok(true),
            PENDING => Ok(false),
            _ => Err(DRIVER_ERROR),
        }
    }
    pub fn capture(&self, slot: u32, rgba: &mut [u8]) -> Answer {
        ask!(self.capture(slot, rgba.as_mut_ptr(), rgba.len() as u64))
    }
    pub fn wait_idle(&self) {
        let _ = ask!(self.wait_idle());
    }
    /// The last call.
    pub fn destroy(&self) {
        if let Some(f) = self.ops.destroy {
            // SAFETY: as said above `ask`.
            unsafe { f(self.me) }
        }
    }
    pub fn surface(&self, pump: bool) -> Answer<Surface> {
        let mut found = Surface::default();
        if pump { ask!(self.surface_pump(&mut found)) } else { ask!(self.surface_info(&mut found)) }.map(|()| found)
    }
    pub fn has_buffers(&self) -> bool {
        let o = &self.ops;
        o.buffer.is_some() && o.buffer_map.is_some() && o.buffer_read.is_some() && o.buffer_write.is_some() && o.buffer_flush.is_some()
    }
    pub fn buffer(&self, desc: &BufferDesc) -> Answer<*mut c_void> {
        let mut made = ptr::null_mut();
        ask!(self.buffer(desc, &mut made))?;
        if made.is_null() { Err(DRIVER_ERROR) } else { Ok(made) }
    }
    pub fn map(&self, payload: *mut c_void, offset: u64, bytes: u64) -> Answer<*mut c_void> {
        let mut mapping = ptr::null_mut();
        ask!(self.buffer_map(payload, offset, bytes, &mut mapping))?;
        if mapping.is_null() { Err(DRIVER_ERROR) } else { Ok(mapping) }
    }
    /// # Safety
    /// `out` has room for `bytes`.
    pub unsafe fn read(&self, payload: *mut c_void, offset: u64, out: *mut c_void, bytes: u64) -> Answer {
        ask!(self.buffer_read(payload, offset, out, bytes))
    }
    /// # Safety
    /// `data` holds `bytes`.
    pub unsafe fn write(&self, payload: *mut c_void, offset: u64, data: *const c_void, bytes: u64) -> Answer {
        ask!(self.buffer_write(payload, offset, data, bytes))
    }
    pub fn flush(&self, payload: *mut c_void, offset: u64, bytes: u64) -> Answer {
        ask!(self.buffer_flush(payload, offset, bytes))
    }
    pub fn address(&self, payload: *mut c_void) -> Answer<u64> {
        let mut address = 0;
        ask!(self.buffer_address(payload, &mut address)).map(|()| address)
    }
    pub fn resident(&self, payload: *mut c_void, access: u32) -> Answer {
        ask!(self.buffer_resident(payload, access))
    }
    /// On the GPU, in command order.
    pub fn copy(&self, from: (*mut c_void, u64), to: (*mut c_void, u64), bytes: u64) -> Answer {
        ask!(self.buffer_copy(from.0, from.1, to.0, to.1, bytes))
    }
    /// The functions and owner may be there together with a failure: what could not be undone, to close later.
    ///
    /// # Safety
    /// `device` is the one this renderer belongs to; the texts end with a NUL (the second may be null).
    pub unsafe fn stream(&self, device: *mut Device, vocabulary: *const c_char, captures: *const c_char) -> (Answer, stream::Ops, Me) {
        let (mut ops, mut me) = (stream::Ops::NONE, ptr::null_mut());
        let made = ask!(self.stream_open(device, vocabulary, captures, &mut ops, &mut me));
        (made, ops, me)
    }
    pub fn streams(&self) -> bool {
        self.ops.stream_open.is_some()
    }
    /// # Safety
    /// The sink accepts `user` until another one, or none, is set.
    pub unsafe fn pointer_sink(&self, sink: PointerSink, user: *mut c_void) -> Answer {
        ask!(self.pointer_sink(sink, if sink.is_some() { user } else { ptr::null_mut() }))
    }
    /// # Safety
    /// As for `pointer_sink`.
    pub unsafe fn input_sink(&self, sink: InputSink, user: *mut c_void) -> Answer {
        ask!(self.input_sink(sink, if sink.is_some() { user } else { ptr::null_mut() }))
    }
    pub fn activate(&self) -> Answer {
        ask!(self.surface_activate())
    }
    pub fn post_key(&self, code: u32, down: u32) -> Answer {
        ask!(self.post_key(code, down))
    }
    /// # Safety
    /// A `fgo_overlay_frame` or null, whose pixels live until the next call, and a `fgo_overlay_target` or null.
    pub unsafe fn overlay(&self, frame: *const c_void, target: *mut c_void) -> Answer {
        ask!(self.overlay(frame, target))
    }
    pub fn window_mode(&self, mode: u32) -> Answer {
        ask!(self.window_mode(mode))
    }
}

unsafe extern "C" {
    /// The renderers this program was built with (`src/core/backends.c`).
    pub fn fgo_backend_create(kind: u32, desc: *const DeviceDesc, backend: *mut *mut c_void, ops: *mut Ops) -> u32;
}
