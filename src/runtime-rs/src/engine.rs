//! What the runtime and the renderer's core (`graphics`) share of `src/core/graphics.h`.
pub use crate::graphics::{
    Device,
    ffi::{
        fgo_device_create, fgo_device_destroy, fgo_device_drain, fgo_device_surface_info, fgo_device_surface_pump, fgo_draw_record, fgo_frame_begin,
        fgo_frame_cancel, fgo_frame_end, fgo_frame_flush, fgo_pass_begin, fgo_resource_release, fgo_texture_create,
    },
};
use crate::{
    devices::Image,
    graphics::{View, latest_temporal},
    ui_canvas::Canvas,
};
use std::ffi::{c_char, c_void};

const _: () = assert!(size_of::<Image>() == 24);

/// `fgo_diagnostics`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Diagnostics {
    pub write: Option<unsafe extern "C" fn(*mut c_void, u32, *const c_char)>,
    pub user: *mut c_void,
}
pub type Capture = Option<unsafe extern "C" fn(*mut c_void, u64, *const u8, u64)>;
/// `fgo_device_desc`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct DeviceDesc {
    pub width: u32,
    pub height: u32,
    pub vertex_segment_bytes: u64,
    pub uniform_segment_bytes: u64,
    pub capture: Capture,
    pub capture_user: *mut c_void,
    pub diagnostics: Diagnostics,
}
/// `fgo_surface_info`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Surface {
    pub version: u32,
    pub backend: u32,
    pub client_width: u32,
    pub client_height: u32,
    pub render_width: u32,
    pub render_height: u32,
    pub windowed: u32,
    pub presentable: u32,
    pub close_requested: u32,
    pub messages_pumped: u32,
    pub scaled_presentation: u32,
}
/// `fgo_texture_desc`.
#[repr(C)]
pub struct TextureDesc {
    pub width: u32,
    pub height: u32,
    pub format: u32,
    pub render_target: u32,
    pub rgba: *const u8,
    pub byte_count: u64,
}
/// `fgo_pass`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Pass {
    pub target: u32,
    pub clear_rgba: [f32; 4],
    pub clear_depth: f32,
}
/// `fgo_draw`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Draw {
    pub index_count: u32,
    pub instance_count: u32,
    pub index_format: u32,
    pub first_index: u32,
    pub primitive: u32,
    pub indices: View,
    pub vertices: [View; 3],
    pub uniform: View,
    pub stream_count: u32,
    /// A texture with its sampler.
    pub texture_sampler: u32,
    pub blend: u32,
    pub depth_test: u32,
    pub depth_write: u32,
    pub cull_back: u32,
}

/// `fgo_ui_event`: what the host plays the game's own sounds for.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(u32)]
pub enum Cue {
    Move = 1,
    Confirm,
    Cancel,
    Open,
    Close,
    Error,
    Change,
}
/// `FGO_POINTER_*`.
pub const POINTER_DOWN: u32 = 1;
pub const POINTER_MOVE: u32 = 2;
pub const POINTER_UP: u32 = 3;
pub const POINTER_RESET: u32 = 4;
/// `fgo_pointer_event`: 0..65535 over the picture.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Pointer {
    pub kind: u32,
    pub x: u16,
    pub y: u16,
}
impl Pointer {
    /// The pixel of a picture of this size.
    pub fn pixel(&self, [w, h]: [u32; 2]) -> [i32; 2] {
        let at = |n: u16, size: u32| (f32::from(n) / 65535.0 * (size - 1) as f32) as i32;
        [at(self.x, w), at(self.y, h)]
    }
}
/// `FGO_HOST_*` and `fgo_host_input_event`.
pub const KEY_DOWN: u32 = 1;
pub const FOCUS_LOST: u32 = 3;
pub const FOCUS_GAINED: u32 = 4;
pub const TYPED: u32 = 5;
#[repr(C)]
#[derive(Clone, Copy)]
pub struct HostEvent {
    pub kind: u32,
    pub code: u32,
}
/// `fgo_overlay_layer`: a picture over the frame, whose pixels stay valid until the next call.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Layer {
    pub x: i32,
    pub y: i32,
    pub w: u32,
    pub h: u32,
    pub pixels: *const u32,
    pub version: u64,
}
impl Layer {
    pub const NONE: Self = Self { x: 0, y: 0, w: 0, h: 0, pixels: std::ptr::null(), version: 0 };
}
/// Pixels that are drawn again only when something changed.
#[derive(Default)]
pub struct Picture {
    px: Vec<u32>,
    pub w: i32,
    pub h: i32,
    version: u64,
}
impl Picture {
    /// Cleared, for a new drawing.
    pub fn start(&mut self, w: i32, h: i32) -> Canvas<'_> {
        (self.w, self.h) = (w, h);
        self.version += 1;
        Canvas::over(&mut self.px, w, h)
    }
    /// None before the first drawing.
    pub fn at(&self, x: i32, y: i32) -> Option<Layer> {
        (!self.px.is_empty()).then_some(Layer { x, y, w: self.w as u32, h: self.h as u32, pixels: self.px.as_ptr(), version: self.version })
    }
}

/// `fgo_temporal_status`: what the temporal upscaler of the last frame was. Texts end with a NUL.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Temporal {
    /// Bit 1 FSR 2, bit 2 DLSS, bit 3 the FSR SDK.
    pub available: u32,
    /// 0 none selected, 1 ready, 2 unavailable or stopped.
    pub state: u32,
    pub render: [u32; 2],
    pub output: [u32; 2],
    pub gpu_ms: f32,
    pub label: [u8; 96],
    pub reason: [u8; 160],
    pub kind: u32,
    pub quality: u32,
    pub generation: u32,
    pub optimal_scale: f32,
    pub dlss_reason: [u8; 160],
}
impl Temporal {
    pub const NONE: Self = Self {
        available: 0,
        state: 0,
        render: [0; 2],
        output: [0; 2],
        gpu_ms: 0.0,
        label: [0; 96],
        reason: [0; 160],
        kind: 0,
        quality: 0,
        generation: 0,
        optimal_scale: 0.0,
        dlss_reason: [0; 160],
    };
    pub fn latest() -> Self {
        latest_temporal()
    }
}
