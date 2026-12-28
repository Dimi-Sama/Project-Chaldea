//! The part of SDL3 the runtime uses (static library of the build, `FGO_SDL3_ROOT`).
use std::ffi::{CStr, c_char, c_int, c_void};

pub const INIT_AUDIO: u32 = 0x10;
pub const INIT_VIDEO: u32 = 0x20;
pub const INIT_GAMEPAD: u32 = 0x2000;
pub const NO_SIGNAL_HANDLERS: &CStr = c"SDL_NO_SIGNAL_HANDLERS";
pub const AUDIO_S16LE: u32 = 0x8010;
pub const DEFAULT_PLAYBACK: u32 = 0xffff_ffff;

#[repr(C)]
pub struct SdlGamepad {
    _opaque: [u8; 0],
}
#[repr(C)]
pub struct AudioStream {
    _opaque: [u8; 0],
}
/// `SDL_AudioSpec`.
#[repr(C)]
#[derive(Default)]
pub struct AudioSpec {
    pub format: u32,
    pub channels: c_int,
    pub freq: c_int,
}
/// `SDL_DisplayMode`.
#[repr(C)]
pub struct DisplayMode {
    pub display: u32,
    pub format: u32,
    pub w: c_int,
    pub h: c_int,
    pub pixel_density: f32,
    pub refresh_rate: f32,
    pub refresh_rate_numerator: c_int,
    pub refresh_rate_denominator: c_int,
    pub internal: *mut c_void,
}
#[repr(C)]
pub struct SdlWindow {
    _opaque: [u8; 0],
}
pub const WINDOW_FULLSCREEN: u64 = 0x1;
pub const WINDOW_HIDDEN: u64 = 0x8;
pub const WINDOW_MINIMIZED: u64 = 0x40;
pub const WINDOW_INPUT_FOCUS: u64 = 0x200;
pub const WINDOW_HIGH_PIXEL_DENSITY: u64 = 0x2000;
pub const WINDOW_VULKAN: u64 = 0x1000_0000;
/// `SDL_GETEVENT`.
pub const GET_EVENT: c_int = 2;
/// `SDL_Rect`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Rect {
    pub x: c_int,
    pub y: c_int,
    pub w: c_int,
    pub h: c_int,
}
/// `SDL_EVENT_*`.
pub mod event {
    pub const QUIT: u32 = 0x100;
    pub const WILL_ENTER_BACKGROUND: u32 = 0x103;
    pub const DID_ENTER_BACKGROUND: u32 = 0x104;
    pub const DID_ENTER_FOREGROUND: u32 = 0x106;
    pub const FOCUS_GAINED: u32 = 0x20e;
    pub const FOCUS_LOST: u32 = 0x20f;
    pub const CLOSE_REQUESTED: u32 = 0x210;
    pub const KEY_DOWN: u32 = 0x300;
    pub const KEY_UP: u32 = 0x301;
    pub const TEXT_INPUT: u32 = 0x303;
    pub const MOTION: u32 = 0x400;
    pub const BUTTON_DOWN: u32 = 0x401;
    pub const BUTTON_UP: u32 = 0x402;
    /// The first of the joysticks' and gamepads'.
    pub const JOYSTICKS: u32 = 0x600;
    pub const FINGER_DOWN: u32 = 0x700;
    pub const FINGER_UP: u32 = 0x701;
    pub const FINGER_MOTION: u32 = 0x702;
    pub const FINGER_CANCELED: u32 = 0x703;
    pub const LAST: u32 = 0xffff;
}
/// The start of the events of a window (`SDL_WindowEvent`).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Common {
    pub kind: u32,
    pub reserved: u32,
    pub time: u64,
    pub window: u32,
}
/// `SDL_KeyboardEvent`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Key {
    pub kind: u32,
    pub reserved: u32,
    pub time: u64,
    pub window: u32,
    pub which: u32,
    pub scancode: u32,
    pub key: u32,
    pub modifiers: u16,
    pub raw: u16,
    pub down: bool,
    pub repeat: bool,
}
/// `SDL_TextInputEvent`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Text {
    pub common: Common,
    pub text: *const c_char,
}
/// `SDL_MouseMotionEvent`, without its movement.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Motion {
    pub kind: u32,
    pub reserved: u32,
    pub time: u64,
    pub window: u32,
    pub which: u32,
    pub state: u32,
    pub x: f32,
    pub y: f32,
}
/// `SDL_MouseButtonEvent`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Button {
    pub kind: u32,
    pub reserved: u32,
    pub time: u64,
    pub window: u32,
    pub which: u32,
    pub button: u8,
    pub down: bool,
    pub clicks: u8,
    pub padding: u8,
    pub x: f32,
    pub y: f32,
}
/// `SDL_TouchFingerEvent`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Finger {
    pub kind: u32,
    pub reserved: u32,
    pub time: u64,
    pub touch: u64,
    pub finger: u64,
    pub x: f32,
    pub y: f32,
    pub dx: f32,
    pub dy: f32,
    pub pressure: f32,
    pub window: u32,
}
/// `SDL_Event`; the kind says which part is there.
#[repr(C)]
pub union Event {
    pub common: Common,
    pub key: Key,
    pub text: Text,
    pub motion: Motion,
    pub button: Button,
    pub finger: Finger,
    all: [u64; 16],
}
impl Default for Event {
    fn default() -> Self {
        Self { all: [0; 16] }
    }
}
impl Event {
    pub fn kind(&self) -> u32 {
        // SAFETY: every kind begins with it.
        unsafe { self.common.kind }
    }
}
const _: () = assert!(
    size_of::<Event>() == 128
        && std::mem::offset_of!(Key, repeat) == 37
        && std::mem::offset_of!(Text, text) == 24
        && std::mem::offset_of!(Motion, x) == 28
        && std::mem::offset_of!(Button, x) == 28
        && std::mem::offset_of!(Finger, window) == 52
);
pub type StreamCallback = unsafe extern "C" fn(*mut c_void, *mut AudioStream, c_int, c_int);

unsafe extern "C" {
    pub fn SDL_SetMainReady();
    pub fn SDL_SetHint(name: *const c_char, value: *const c_char) -> bool;
    pub fn SDL_InitSubSystem(flags: u32) -> bool;
    pub fn SDL_QuitSubSystem(flags: u32);
    pub fn SDL_WasInit(flags: u32) -> u32;
    pub fn SDL_free(memory: *mut c_void);
    pub fn SDL_PumpEvents();
    pub fn SDL_FlushEvents(first: u32, last: u32);

    pub fn SDL_GetGamepads(count: *mut c_int) -> *mut u32;
    pub fn SDL_OpenGamepad(id: u32) -> *mut SdlGamepad;
    pub fn SDL_CloseGamepad(pad: *mut SdlGamepad);
    pub fn SDL_GamepadConnected(pad: *mut SdlGamepad) -> bool;
    pub fn SDL_GetGamepadButton(pad: *mut SdlGamepad, button: c_int) -> bool;
    pub fn SDL_GetGamepadAxis(pad: *mut SdlGamepad, axis: c_int) -> i16;
    pub fn SDL_GetGamepadName(pad: *mut SdlGamepad) -> *const c_char;
    pub fn SDL_GetGamepadType(pad: *mut SdlGamepad) -> c_int;
    pub fn SDL_GetGamepadStringForType(kind: c_int) -> *const c_char;
    pub fn SDL_GetGamepadVendor(pad: *mut SdlGamepad) -> u16;
    pub fn SDL_GetGamepadProduct(pad: *mut SdlGamepad) -> u16;

    pub fn SDL_GetPrimaryDisplay() -> u32;
    pub fn SDL_GetDesktopDisplayMode(display: u32) -> *const DisplayMode;

    pub fn SDL_GetCurrentDisplayMode(display: u32) -> *const DisplayMode;
    pub fn SDL_GetDisplayUsableBounds(display: u32, area: *mut Rect) -> bool;
    pub fn SDL_GetCurrentVideoDriver() -> *const c_char;

    pub fn SDL_CreateWindow(title: *const c_char, w: c_int, h: c_int, flags: u64) -> *mut SdlWindow;
    pub fn SDL_DestroyWindow(window: *mut SdlWindow);
    pub fn SDL_GetWindowID(window: *mut SdlWindow) -> u32;
    pub fn SDL_GetWindowFlags(window: *mut SdlWindow) -> u64;
    pub fn SDL_GetDisplayForWindow(window: *mut SdlWindow) -> u32;
    pub fn SDL_GetWindowPixelDensity(window: *mut SdlWindow) -> f32;
    pub fn SDL_GetWindowSize(window: *mut SdlWindow, w: *mut c_int, h: *mut c_int) -> bool;
    pub fn SDL_GetWindowSizeInPixels(window: *mut SdlWindow, w: *mut c_int, h: *mut c_int) -> bool;
    pub fn SDL_GetWindowBordersSize(window: *mut SdlWindow, top: *mut c_int, left: *mut c_int, bottom: *mut c_int, right: *mut c_int) -> bool;
    pub fn SDL_SetWindowSize(window: *mut SdlWindow, w: c_int, h: c_int) -> bool;
    pub fn SDL_SetWindowPosition(window: *mut SdlWindow, x: c_int, y: c_int) -> bool;
    pub fn SDL_SetWindowFullscreen(window: *mut SdlWindow, on: bool) -> bool;
    pub fn SDL_SetWindowFullscreenMode(window: *mut SdlWindow, mode: *const DisplayMode) -> bool;
    pub fn SDL_SyncWindow(window: *mut SdlWindow) -> bool;
    pub fn SDL_ShowWindow(window: *mut SdlWindow) -> bool;
    pub fn SDL_HideWindow(window: *mut SdlWindow) -> bool;
    pub fn SDL_RaiseWindow(window: *mut SdlWindow) -> bool;
    pub fn SDL_StartTextInput(window: *mut SdlWindow) -> bool;
    pub fn SDL_GetKeyboardFocus() -> *mut SdlWindow;
    pub fn SDL_CaptureMouse(on: bool) -> bool;
    pub fn SDL_PeepEvents(events: *mut Event, count: c_int, action: c_int, first: u32, last: u32) -> c_int;
    pub fn SDL_PushEvent(event: *mut Event) -> bool;
    pub fn SDL_Vulkan_LoadLibrary(path: *const c_char) -> bool;
    #[cfg(feature = "engine")]
    pub fn SDL_Vulkan_CreateSurface(window: *mut SdlWindow, instance: ash::vk::Instance, allocator: *const c_void, surface: *mut ash::vk::SurfaceKHR) -> bool;

    pub fn SDL_OpenAudioDeviceStream(device: u32, spec: *const AudioSpec, callback: Option<StreamCallback>, user: *mut c_void) -> *mut AudioStream;
    pub fn SDL_GetAudioStreamDevice(stream: *mut AudioStream) -> u32;
    pub fn SDL_GetAudioDeviceFormat(device: u32, spec: *mut AudioSpec, frames: *mut c_int) -> bool;
    pub fn SDL_PutAudioStreamData(stream: *mut AudioStream, data: *const c_void, bytes: c_int) -> bool;
    pub fn SDL_ResumeAudioStreamDevice(stream: *mut AudioStream) -> bool;
    pub fn SDL_PauseAudioStreamDevice(stream: *mut AudioStream) -> bool;
    pub fn SDL_ClearAudioStream(stream: *mut AudioStream) -> bool;
    pub fn SDL_DestroyAudioStream(stream: *mut AudioStream);
}
