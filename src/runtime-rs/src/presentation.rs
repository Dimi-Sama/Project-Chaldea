//! What the windows share: where the picture is in one and where in it the pointer is (contract: `src/core/presentation.h`),
//! and the events they send (`graphics.h`, `host_input.h`).
use std::ffi::c_void;

/// A place in physical pixels.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Place {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}
/// The largest place of the picture's shape in the middle of the window; nothing for a side of 0.
pub fn fit([w, h]: [u32; 2], [across, down]: [u32; 2]) -> Place {
    if w == 0 || h == 0 || across == 0 || down == 0 {
        return Place::default();
    }
    let [w, h, across, down] = [w, h, across, down].map(u64::from);
    let (width, height) = if across * h <= down * w { (across, across * h / w) } else { (down * w / h, down) };
    let (width, height) = (width.max(1), height.max(1));
    Place { x: ((across - width) / 2) as u32, y: ((down - height) / 2) as u32, width: width as u32, height: height as u32 }
}
impl Place {
    /// A window position as 0..=65535 of the picture. None on a bar, unless a pointer already held is kept at the edge.
    #[cfg_attr(not(any(windows, feature = "sdl3")), allow(dead_code))]
    pub fn pointer(self, x: f64, y: f64, held: bool) -> Option<(u16, u16)> {
        let (x, y) = (x - f64::from(self.x), y - f64::from(self.y));
        let inside = x >= 0.0 && y >= 0.0 && x < f64::from(self.width) && y < f64::from(self.height);
        let along = |at: f64, side: u32| match f64::from(side) - 1.0 {
            _ if at <= 0.0 || side <= 1 => 0,
            last if at >= last => u16::MAX,
            last => (at * f64::from(u16::MAX) / last) as u16,
        };
        (self.width != 0 && self.height != 0 && (held || inside)).then(|| (along(x, self.width), along(y, self.height)))
    }
}

/// `fgo_pointer_event`.
#[repr(C)]
pub struct PointerEvent {
    pub kind: u32,
    pub x: u16,
    pub y: u16,
}
/// `fgo_host_input_event`.
#[repr(C)]
pub struct InputEvent {
    pub kind: u32,
    pub code: u32,
}
pub type PointerSink = Option<unsafe extern "C" fn(*mut c_void, *const PointerEvent)>;
pub type InputSink = Option<unsafe extern "C" fn(*mut c_void, *const InputEvent)>;

/// `FGO_POINTER_*`.
pub mod pointer {
    pub const DOWN: u32 = 1;
    pub const MOVE: u32 = 2;
    pub const UP: u32 = 3;
    pub const RESET: u32 = 4;
}
/// `FGO_HOST_*`.
pub mod host {
    pub const KEY_DOWN: u32 = 1;
    pub const KEY_UP: u32 = 2;
    pub const FOCUS_LOST: u32 = 3;
    pub const FOCUS_GAINED: u32 = 4;
    pub const TEXT: u32 = 5;
}
/// `FGO_KEY_MOUSE_*`: the buttons other than the pointer's.
pub mod mouse {
    pub const RIGHT: u32 = 0x101;
    pub const MIDDLE: u32 = 0x102;
    pub const X1: u32 = 0x103;
    pub const X2: u32 = 0x104;
}
/// Whether closing the window hides it at once; `FGO_WINDOW_CLOSE_HIDE=0` leaves it until its end, to look at the shutdown.
pub fn hides_when_closed() -> bool {
    std::env::var_os("FGO_WINDOW_CLOSE_HIDE").is_none_or(|v| v != "0")
}
