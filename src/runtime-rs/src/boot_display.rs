//! The game's drawable over the runtime's measured presentation surface (contract: `src/runtime/boot_display.h`). No window,
//! GL context or extension of a guest is imitated.
use crate::{
    Status,
    blob::Result,
    engine::*,
    runtime::{RUNNING, Runtime, fgo_runtime_graphics, fgo_runtime_state},
};
use std::{
    ffi::c_char,
    thread::{self, ThreadId},
};

const WINDOWED: u32 = 1;
const EXCLUSIVE: u32 = 2;

/// `fgo_boot_display_desc`.
#[repr(C)]
pub struct Desc {
    pub(crate) version: u32,
    pub(crate) runtime: *const Runtime,
    pub(crate) client_width: u32,
    pub(crate) client_height: u32,
    pub(crate) mode: u32,
}
/// `fgo_boot_render_capabilities`.
#[repr(C)]
pub struct Capabilities {
    version: u32,
    backend: u32,
    /// RGBA8 target, 16-bit triangle indices, one instance, explicit buffer ranges, frame fences, owned shaders.
    offered: [u32; 6],
    /// Legacy GL extensions, compatibility profile, robust access, guest window callbacks.
    absent: [u32; 4],
}
impl Capabilities {
    /// An RGBA8 target, fences for the frames, and our own shaders.
    pub(crate) fn draws_our_frames(&self) -> bool {
        [0, 4, 5].iter().all(|&i| self.offered[i] != 0)
    }
    pub(crate) fn window_callbacks(&self) -> u32 {
        self.absent[3]
    }
}
/// `fgo_boot_display_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Stats {
    semantic_frames: u64,
    semantic_draws: u64,
    pumps: u64,
    unsupported_legacy_queries: u64,
    cancelled_frames: u64,
    measured_client_width: u32,
    measured_client_height: u32,
}
/// `fgo_boot_display`: used on the thread that made it.
pub struct Display {
    runtime: *const Runtime,
    device: *mut Device,
    owner: ThreadId,
    backend: u32,
    size: (u32, u32),
    /// A frame is being recorded.
    active: bool,
    closing: bool,
    target: u32,
    stats: Stats,
}
/// The size the game asked for is the one rendered; only a backend that scales may show it in other window pixels.
fn matches(s: &Surface, size: (u32, u32)) -> bool {
    (s.render_width, s.render_height) == size && (s.scaled_presentation != 0 || (s.client_width, s.client_height) == size)
}
fn surface(device: *mut Device, ask: unsafe extern "C" fn(*mut Device, *mut Surface) -> u32) -> Result<Surface> {
    let mut found = Surface::default();
    // SAFETY: the runtime's live device, on its thread.
    Status::check(unsafe { ask(device, &mut found) }).map(|()| found)
}
impl Display {
    fn new(d: &Desc) -> Result<Self> {
        const RGBA8: u32 = 1;
        let size = (d.client_width, d.client_height);
        let side = 1..=4096;
        // SAFETY: a runtime the owner lends until the display ends.
        let running = !d.runtime.is_null() && unsafe { fgo_runtime_state(d.runtime) } == RUNNING;
        if d.version != 1 || !running || !side.contains(&size.0) || !side.contains(&size.1) || !matches!(d.mode, WINDOWED | EXCLUSIVE) {
            return Err(Status::Invalid);
        }
        // SAFETY: as above.
        let device = unsafe { fgo_runtime_graphics(d.runtime) };
        if d.mode != WINDOWED || device.is_null() {
            return Err(Status::Unavailable);
        }
        let measured = surface(device, fgo_device_surface_info)?;
        if measured.presentable == 0 || measured.windowed == 0 || !(1..=3).contains(&measured.backend) || !matches(&measured, size) {
            return Err(Status::Unavailable);
        }
        let desc = TextureDesc { width: size.0, height: size.1, format: RGBA8, render_target: 1, rgba: std::ptr::null(), byte_count: 0 };
        let mut target = 0;
        // SAFETY: a live device and a complete description.
        Status::check(unsafe { fgo_texture_create(device, &desc, &mut target) })?;
        let stats = Stats { measured_client_width: measured.client_width, measured_client_height: measured.client_height, ..Stats::default() };
        Ok(Self { runtime: d.runtime, device, owner: thread::current().id(), backend: measured.backend, size, active: false, closing: false, target, stats })
    }
    fn owned(&self) -> bool {
        self.owner == thread::current().id()
    }
    fn available(&self) -> bool {
        // SAFETY: lent until the display ends.
        self.owned() && !self.closing && unsafe { fgo_runtime_state(self.runtime) } == RUNNING
    }
    fn begin(&mut self, rgba: [f32; 4], depth: f32) -> Result<()> {
        if self.active || !rgba.iter().chain([&depth]).all(|v| (0.0..=1.0).contains(v)) {
            return Err(Status::Invalid);
        }
        let s = surface(self.device, fgo_device_surface_info)?;
        if s.presentable == 0 || s.close_requested != 0 || !matches(&s, self.size) {
            return Err(Status::Unavailable);
        }
        // SAFETY: the live device, on its thread.
        Status::check(unsafe { fgo_frame_begin(self.device) })?;
        self.active = true;
        // SAFETY: as above.
        Status::check(unsafe { fgo_pass_begin(self.device, &Pass { target: self.target, clear_rgba: rgba, clear_depth: depth }) })
    }
    fn end(&mut self) -> Result<()> {
        // SAFETY: the live device, on its thread, with a frame begun.
        unsafe {
            Status::check(fgo_frame_flush(self.device))?;
            Status::check(fgo_frame_end(self.device))?;
        }
        self.active = false;
        self.stats.semantic_frames += 1;
        Ok(())
    }
    fn cancel(&mut self) -> Result<()> {
        // SAFETY: as in `end`.
        Status::check(unsafe { fgo_frame_cancel(self.device) })?;
        self.active = false;
        self.stats.cancelled_frames += 1;
        Ok(())
    }
    fn drain(&self) -> Result<()> {
        // SAFETY: the live device, on its thread.
        Status::check(unsafe { fgo_device_drain(self.device) })
    }
}

pub(crate) mod ffi {
    use super::*;

    unsafe fn available<'a>(d: *mut Display) -> Option<&'a mut Display> {
        // SAFETY: the promise of the functions below.
        unsafe { d.as_mut() }.filter(|d| d.available())
    }
    unsafe fn owned<'a>(d: *mut Display) -> Option<&'a mut Display> {
        // SAFETY: the promise of the functions below.
        unsafe { d.as_mut() }.filter(|d| d.owned())
    }
    /// # Safety
    /// Every function here: pointers are null or valid, a display comes from `fgo_boot_display_create`, whose runtime
    /// outlives it.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_create(desc: *const Desc, out: *mut *mut Display) -> Status {
        if out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(std::ptr::null_mut());
            desc.as_ref().ok_or(Status::Invalid).and_then(Display::new).map(|d| out.write(Box::into_raw(Box::new(d)))).into()
        }
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_info(d: *mut Display, out: *mut Surface) -> u32 {
        // SAFETY: the caller's promise.
        match unsafe { available(d) } {
            Some(d) if !out.is_null() => unsafe { fgo_device_surface_info(d.device, out) }, // SAFETY: as above.
            _ => Status::Invalid as u32,
        }
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_pump(d: *mut Display, out: *mut Surface) -> u32 {
        // SAFETY: the caller's promise. The pump may call the owner's input sinks, which do not use the display.
        unsafe {
            let Some(device) = available(d).filter(|_| !out.is_null()).map(|d| d.device) else { return Status::Invalid as u32 };
            let status = fgo_device_surface_pump(device, out);
            (*d).stats.pumps += u64::from(status == 0);
            status
        }
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_capabilities(d: *mut Display, out: *mut Capabilities) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), false) = (available(d), out.is_null()) else { return Status::Invalid };
            out.write(Capabilities { version: 1, backend: d.backend, offered: [1; 6], absent: [0; 4] });
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_begin(d: *mut Display, rgba: *const [f32; 4], depth: f32) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { (available(d), rgba.as_ref()) } {
            (Some(d), Some(rgba)) => d.begin(*rgba, depth).into(),
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_draw(d: *mut Display, draw: *const Draw) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(d) = available(d).filter(|d| d.active && !draw.is_null()) else { return Status::Invalid as u32 };
            let status = fgo_draw_record(d.device, draw);
            d.stats.semantic_draws += u64::from(status == 0);
            status
        }
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_end(d: *mut Display) -> Status {
        // SAFETY: the caller's promise.
        unsafe { available(d) }.filter(|d| d.active).map_or(Status::Invalid, |d| d.end().into())
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_cancel(d: *mut Display) -> Status {
        // SAFETY: the caller's promise.
        unsafe { owned(d) }.filter(|d| d.active).map_or(Status::Invalid, |d| d.cancel().into())
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_drain(d: *mut Display) -> Status {
        // SAFETY: the caller's promise.
        unsafe { owned(d) }.filter(|d| !d.active).map_or(Status::Invalid, |d| d.drain().into())
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_device(d: *mut Display, out: *mut *mut Device) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), false) = (available(d), out.is_null()) else { return Status::Invalid };
            out.write(d.device);
        }
        Status::Ok
    }
    fn unsupported(d: Option<&mut Display>) -> Status {
        d.map_or(Status::Invalid, |d| {
            d.stats.unsupported_legacy_queries += 1;
            Status::Unavailable
        })
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_gl_integer(d: *mut Display, _name: u32, out: *mut i32) -> Status {
        // SAFETY: the caller's promise.
        unsupported(unsafe { available(d) }.filter(|_| !out.is_null()))
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_gl_extension(d: *mut Display, _index: u32, out: *mut *const c_char) -> Status {
        // SAFETY: the caller's promise.
        unsupported(unsafe { available(d) }.filter(|_| !out.is_null()))
    }
    /// # Safety
    /// See `fgo_boot_display_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_snapshot(d: *mut Display, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(d), false) = (owned(d), out.is_null()) else { return Status::Invalid };
            out.write(d.stats);
        }
        Status::Ok
    }
    /// A failure leaves the display closing but there, so that the owner can try again.
    ///
    /// # Safety
    /// See `fgo_boot_display_create`; not used after success.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_display_destroy(d: *mut Display) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(display) = owned(d).filter(|d| !d.active) else { return Status::Invalid };
            display.closing = true;
            if let Err(status) = display.drain().and_then(|()| Status::check(fgo_resource_release(display.device, display.target))) {
                return status;
            }
            drop(Box::from_raw(d));
        }
        Status::Ok
    }
}
