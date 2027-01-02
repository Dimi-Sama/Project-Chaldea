//! The in-game overlay: the settings menu, the FPS counter and the controller's touch pointer (contract and input rules:
//! `src/runtime/overlay/overlay.h`). The owner's callbacks run after each call, once the overlay is no longer borrowed, so
//! that they may call it back.
use crate::{
    guest::places::{Place, SCREEN},
    touch_focus::{Asked, Finger, Focus},
    card_box,
    control_hints::{Device, Hints, Pointing},
    gamepad::Family,
    drs_controller::{mode_name, reason_name},
    engine::{Cue, FOCUS_GAINED, FOCUS_LOST, HostEvent, KEY_DOWN, Layer, POINTER_DOWN, POINTER_MOVE, POINTER_RESET, POINTER_UP, Picture, Pointer, Temporal},
    game_input::{Bindings, Direction, Pad, Repeat, key, key_name, pad},
    overlay_cards::Cards,
    settings_store::{DISPLAY, DLSS, FSR_SDK, FSR1, FSR2, Key, NOW, RESTART, Settings, Text, apply_class},
    ui_canvas::{Font, LEFT, RIGHT, rect, rgba},
};
use std::{borrow::Cow, collections::VecDeque, ffi::c_int};

/// The pad's buttons in bit order.
const PAD_LABELS: [&str; 17] = ["A", "B", "X", "Y", "Back", "Guide", "Start", "L3", "R3", "LB", "RB", "Up", "Down", "Left", "Right", "LT", "RT"];

/// `fgo_overlay_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(crate) struct Stats {
    pub now_ns: u64,
    pub sim_passes: u64,
    pub render_passes: u64,
    pub work_ms: f32,
    pub fps_cap: u32,
    pub render: [u32; 2],
    pub internal: [u32; 2],
    pub drs_scale: f32,
    pub vp3d: [u32; 2],
    pub taa: u32,
    pub drs_mode: u32,
    pub drs_branch: u32,
    pub drs_reason: u32,
    pub drs_used: f32,
    pub drs_game: f32,
    pub drs_target_fps: f32,
    pub gpu_busy_ms: f32,
    pub gpu_span_ms: f32,
    pub mode_main: u32,
    pub mode_sub: u32,
    pub mode_valid: u32,
}
impl Stats {
    /// The 3D scale in use: the measured viewport against the internal size, or the frame's decision before one was measured.
    fn scale(&self) -> f32 {
        if self.vp3d[0] != 0 && self.internal[0] != 0 { self.vp3d[0] as f32 / self.internal[0] as f32 } else { self.drs_used }
    }
    fn scaled(&self) -> [u32; 2] {
        self.internal.map(|n| (n as f32 * self.scale()).round() as u32)
    }
}
/// `fgo_overlay_target`.
#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Target {
    pub view: [u32; 2],
    pub swap: [u32; 2],
    pub frame: [u32; 2],
    pub presents: u64,
    pub gpu_frame_ms: f32,
    pub device: [u8; 128],
    pub api: [u8; 48],
    pub present_mode: [u8; 16],
    pub display: [u32; 2],
    pub display_hz: u32,
}
/// `fgo_overlay_counters`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub(crate) struct Counters {
    pub menu_opens: u64,
    pub menu_redraws: u64,
    pub fps_redraws: u64,
    pub touch_taps: u64,
    pub touch_moves: u64,
    pub pad_frames_held_back: u64,
    pub saves: u64,
    pub save_errors: u64,
    pub redraw_ms_max: f64,
}
const LAYERS: usize = 4;
/// `fgo_overlay_frame`.
#[repr(C)]
pub(crate) struct Frame {
    count: u32,
    layer: [Layer; LAYERS],
}

/// Up to the NUL.
fn text(t: &[u8]) -> &[u8] {
    t.split(|&c| c == 0).next().unwrap_or_default()
}
fn string(t: &[u8]) -> Cow<'_, str> {
    String::from_utf8_lossy(text(t))
}
/// What a C buffer of `room` bytes keeps of it.
fn cut(mut t: Vec<u8>, room: usize) -> Vec<u8> {
    t.truncate(room - 1);
    t
}
fn size([w, h]: [u32; 2]) -> String {
    format!("{w}x{h}")
}

/* ---- the menu's rows ---- */

type Names = &'static [&'static str];
#[derive(Clone, Copy, PartialEq)]
enum Live {
    Renderer,
    Window,
    Frame,
    Scene,
    Scale,
    Upscaler,
    UpscaleSize,
    Display,
    Gpu,
}
enum Kind {
    Choice(Key, Vec<(u32, &'static str)>),
    TextChoice(Text, Names, Vec<Cow<'static, str>>),
    Range { key: Key, low: u32, high: u32, step: u32, unit: &'static str },
    Preset,
    Info(Vec<u8>),
    Live(Live),
    /// The screen of the cards.
    Cards,
    /// The one that returns to the main menu, or the one that quits; both ask twice.
    Action { returns: bool, armed: bool },
}
struct Item {
    label: Cow<'static, [u8]>,
    kind: Kind,
}
const TABS: [&str; 5] = ["Graphics", "Display", "Advanced", "Controls", "General"];
const BUTTONS: [&str; 3] = ["Apply", "Cancel", "Defaults"];
const APPLY: usize = 0;
const CANCEL: usize = 1;
const DEFAULTS: usize = 2;
const ON_OFF: Names = &["Off", "On"];
const MODES: [&str; 7] = ["", "hdtv720", "wxga3", "hdtv1080", "wqhd", "uhd", "auto"];
const MODE_SIZES: [[u32; 2]; 7] = [[0, 0], [1280, 720], [1600, 900], [1920, 1080], [2560, 1440], [3840, 2160], [0, 0]];
const MODE_NAMES: [&str; 7] = ["Default (automatic)", "1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160", "Automatic"];
const UPSCALERS: [&str; 5] = ["Off", "AMD FSR 1 (whole frame)", "AMD FSR 2.2.1 (temporal)", "NVIDIA DLSS Super Resolution", "AMD FSR (SDK 2.4: FSR 4.1 / 3.1)"];
const UPSCALERS_MISSING: [&str; 5] =
    ["Off", "AMD FSR 1 (whole frame)", "AMD FSR 2 (not in this build)", "NVIDIA DLSS (not available here: see Advanced)", "AMD FSR 4.1 / 3.1 (choose it in the launcher)"];
/* the quality presets: the per-axis ratios the SDKs publish; DLSS names its native-resolution mode DLAA */
#[rustfmt::skip]
const QUALITIES: Names = &["Follow the 3D render scale", "Native (anti-aliasing only)", "Quality (1/1.5)", "Balanced (1/1.7)", "Performance (1/2)", "Ultra Performance (1/3)"];
#[rustfmt::skip]
const QUALITIES_DLSS: Names = &["Follow the 3D render scale", "DLAA (native 3D resolution)", "Quality (1/1.5)", "Balanced (SDK size)", "Performance (1/2)", "Ultra Performance (1/3)"];
const RATIOS: [f32; 6] = [0.0, 1.0, 1.0 / 1.5, 1.0 / 1.7, 0.5, 1.0 / 3.0];
const PRESET_KEYS: [Key; 7] = [Key::TargetFps, Key::Taa, Key::RenderScale, Key::ShadowResolution, Key::Bloom, Key::DepthOfField, Key::MotionBlur];
const PRESETS: [(&str, [u32; 7]); 4] =
    [("Balanced", [60, 0, 0, 0, 1, 1, 1]), ("Quality (TAA)", [60, 1, 0, 0, 1, 1, 1]), ("Performance", [60, 0, 0, 1024, 1, 1, 1]), ("Native 3D", [60, 0, 1, 0, 1, 1, 1])];

fn item(label: &'static str, kind: Kind) -> Item {
    Item { label: label.as_bytes().into(), kind }
}
/// Value i has the name i.
fn choice(label: &'static str, key: Key, names: Names) -> Item {
    item(label, Kind::Choice(key, (0..).zip(names.iter().copied()).collect()))
}
fn range(label: &'static str, key: Key, [low, high, step]: [u32; 3], unit: &'static str) -> Item {
    item(label, Kind::Range { key, low, high, step, unit })
}
fn info(label: &'static str, value: impl AsRef<[u8]>) -> Item {
    item(label, Kind::Info(cut(value.as_ref().to_vec(), 96)))
}
fn preset_of(s: &Settings) -> Option<usize> {
    PRESETS.iter().position(|(_, values)| PRESET_KEYS.iter().zip(values).all(|(&k, v)| s[k] == *v))
}
fn text_index(which: Text, texts: Names, s: &Settings) -> usize {
    let value = s.text(which);
    let value = if value.is_empty() && which == Text::Language { b"ja" } else { value };
    texts.iter().position(|t| t.as_bytes() == value).unwrap_or(0)
}
/// `n` steps from `at` in a ring.
fn around(at: usize, n: i32, count: usize) -> usize {
    (at as i64 + i64::from(n)).rem_euclid(count as i64) as usize
}
/// A stick's movement past its dead zone, slow near the centre.
fn shaped([x, y]: [f32; 2], dead: f32) -> [f32; 2] {
    let m = (x * x + y * y).sqrt();
    if m <= dead {
        return [0.0; 2];
    }
    let r = ((m.min(1.0) - dead) / (1.0 - dead)).powf(1.8);
    [x / m * r, y / m * r]
}
impl Item {
    fn fixed(&self) -> bool {
        matches!(self.kind, Kind::Info(_) | Kind::Live(_))
    }
}
/// "e mouse_right  /  X RT".
fn binding_text(b: &Bindings, action: usize) -> String {
    let keys: Vec<_> = b.action_keys[action].iter().filter_map(|&k| key_name(k.into())).collect();
    let pads: Vec<_> = (0..).zip(PAD_LABELS).filter(|(bit, _)| b.action_pad[action] >> bit & 1 != 0).map(|(_, label)| label).collect();
    format!("{}  /  {}", keys.join(" "), if pads.is_empty() { "-".into() } else { pads.join(" ") })
}

/* ---- what the owner is told ---- */

enum Event {
    Apply(Settings, u32),
    Touch(Pointer),
    ReleaseInput,
    Quit,
    ReturnToMenu,
    Cue(Cue),
}

/// The deck's button is pressed for the player, once their choice has changed.
#[derive(Clone, Copy, PartialEq)]
enum Reload {
    No,
    /// Not before the first moment, and no longer after the second one.
    Wait(u64, u64),
    /// Since then, and where.
    Down(u64, [f32; 2]),
}
const RING: usize = 256;
/// The menu's geometry in pixels of the content rectangle, for the drawing and the hit tests.
struct Layout {
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    pad: i32,
    tab_y: i32,
    tab_w: i32,
    tab_h: i32,
    row_h: i32,
    rows_y: i32,
    value_x: i32,
    value_w: i32,
    button_y: i32,
    button_w: i32,
    button_h: i32,
    button_step: i32,
    foot_y: i32,
}

pub struct Overlay {
    host: ffi::Host,
    events: Vec<Event>,
    ini: Vec<u8>,
    cfg: Vec<u8>,
    platform: Vec<u8>,
    build: Vec<u8>,
    quit_label: Vec<u8>,
    session_note: Vec<u8>,
    renderer: Vec<u8>,
    upscalers_available: bool,
    /// The values the session started with, the saved ones, and the menu's.
    boot: Settings,
    saved: Settings,
    edit: Settings,
    bindings: Bindings,
    /// None: the game uses the key.
    menu_key: Option<u32>,
    fps_key: Option<u32>,
    cards_key: Option<u32>,
    start_bound: bool,
    back_bound: bool,
    trigger_bound: bool,

    open: bool,
    /// The screen of the cards, instead of the menu.
    cards: Option<Box<Cards>>,
    reload: Reload,
    /// What the player used last. None: nothing yet.
    by_pad: Option<bool>,
    pad_there: bool,
    hints: Hints,
    tab: usize,
    /// `items.len()`: the buttons.
    row: usize,
    menu_scroll: usize,
    button: usize,
    items: Vec<Item>,
    status: &'static str,
    status_until: u64,
    now: u64,
    repeat: Repeat,
    /// Asked once: the next activation does it.
    quit_armed: bool,
    return_armed: bool,
    /// The renderer draws the menu.
    external: bool,
    no_layers: bool,
    /// The last menu input came from a gamepad.
    pad_input: bool,

    pointer_mode: bool,
    /// The finger on the console's touch pad, whether its press is the touch, and how long the pointer stays.
    #[cfg(fgo_ps5)]
    finger: Option<(u8, [f32; 2])>,
    #[cfg(fgo_ps5)]
    clicked: bool,
    #[cfg(fgo_ps5)]
    shown: f32,
    /// Where the finger came down: a thumb that only lies there takes nothing over from the buttons.
    #[cfg(fgo_ps5)]
    landed: [f32; 2],
    /// The buttons of the game's menus, for a gamepad.
    focus: Focus,
    ways: Repeat,
    ring_of: [i32; 2],
    frame: Picture,
    touch_down: bool,
    real_down: bool,
    touch: [f32; 2],
    pad_ns: u64,
    pad_before: u32,
    /// Buttons the overlay used: held back from the game until released.
    suppress: u32,

    /// Presents and the guest's work in each, newest last.
    ring: VecDeque<(u64, f32)>,
    rates_from: Option<(u64, [u64; 3])>,
    /// Presented, rendered and simulated per second.
    rates: [f64; 3],
    text_due: bool,
    counter_mode: u32,
    average: f32,
    percentiles: [f32; 3],
    work_p50: f32,
    gpu_ms: f32,
    lines: Vec<Vec<u8>>,
    presents_seen: u64,
    stats: Stats,
    target: Option<Target>,

    view: [u32; 2],
    k: f32,
    font: Font<'static>,
    menu: Picture,
    menu_dirty: bool,
    counter: Picture,
    counter_drawn: Vec<Vec<u8>>,
    cursor: Picture,
    cursor_pressed: Option<bool>,
    toast: Picture,
    toast_drawn: bool,
    toast_text: Vec<u8>,
    toast_until: u64,
    counters: Counters,
}
impl Overlay {
    /* ---- rows ---- */

    fn build_page(&mut self) {
        self.items = match TABS[self.tab] {
            /* first, where the menu opens: Start, then A */
            "Graphics" if self.has_cards() => {
                let mut page = vec![item("Cards of your deck", Kind::Cards)];
                page.extend(self.graphics_page());
                page
            }
            "Graphics" => self.graphics_page(),
            "Display" => self.display_page(),
            "Advanced" => self.advanced_page(),
            "Controls" => self.controls_page(),
            _ => self.general_page(),
        };
        self.row = self.row.min(self.items.len());
        self.follow_row();
    }
    fn graphics_page(&self) -> Vec<Item> {
        let s = &self.edit;
        let upscaler = s[Key::Upscaler];
        let mut page = vec![
            item("Preset", Kind::Preset),
            choice(
                "3D render scale",
                Key::RenderScale,
                &["Original (game decides)", "Native (locked 1.0)", "Dynamic Quality", "Dynamic Balanced", "Dynamic Performance", "Custom"],
            ),
        ];
        if s[Key::RenderScale] == 5 {
            page.push(range("  Custom: target FPS (0 = frame target)", Key::DrsTargetFps, [0, 180, 6], ""));
            page.push(range("  Custom: minimum 3D scale", Key::DrsMin, [50, 100, 5], " %"));
            page.push(range("  Custom: maximum 3D scale", Key::DrsMax, [50, 100, 5], " %"));
        }
        if self.upscalers_available {
            /* what this renderer and device can run; a saved choice that cannot run here stays visible as such */
            let available = Temporal::latest().available;
            let offer = |k: u32| {
                let have = k < 2 || available >> (k - 1) & 1 != 0;
                let names = if have { &UPSCALERS } else { &UPSCALERS_MISSING };
                (have || upscaler == k || self.boot[Key::Upscaler] == k).then(|| (k, names[k as usize]))
            };
            page.push(item("Upscaling", Kind::Choice(Key::Upscaler, (0..5).filter_map(offer).collect())));
            if upscaler == FSR1 {
                page.push(range("  FSR 1 sharpening", Key::FsrSharpness, [0, 20, 1], ""));
            }
            if upscaler >= FSR2 {
                page.push(choice("  Upscaling quality", Key::UpscalerQuality, if upscaler == DLSS { QUALITIES_DLSS } else { QUALITIES }));
                page.push(item("  3D resolution", Kind::Live(Live::UpscaleSize)));
                match upscaler {
                    FSR2 => page.push(range("  FSR 2 sharpening", Key::UpscalerSharpness, [0, 10, 1], "")),
                    FSR_SDK => page.push(range("  FSR sharpening", Key::UpscalerSharpness, [0, 10, 1], "")),
                    _ => {}
                }
            }
        } else {
            page.push(info("Upscaling", "Needs the Vulkan renderer"));
        }
        page.push(choice("TAA", Key::Taa, &["Off", "On (the game's TAA)"]));
        page.push(item("Shadow resolution", Kind::Choice(Key::ShadowResolution, vec![(0, "Game default"), (1024, "1024"), (2048, "2048"), (4096, "4096")])));
        page.push(choice("Bloom", Key::Bloom, ON_OFF));
        page.push(choice("Depth of field", Key::DepthOfField, ON_OFF));
        page.push(choice("Motion blur", Key::MotionBlur, ON_OFF));
        page
    }
    fn display_page(&self) -> Vec<Item> {
        /* the game's own frame against the display: a larger one is shown downsampled, never called a display mode */
        let display = self.target.map(|t| t.display).filter(|d| d[0] != 0);
        let tagged = |(name, size): (&'static str, [u32; 2])| match display.filter(|_| size[0] != 0) {
            Some(d) if size[0] > d[0] || size[1] > d[1] => format!("{name} (> display)").into(),
            Some(d) if size == d => format!("{name} (display)").into(),
            _ => Cow::from(name),
        };
        let fps = [(60, "60 (original)"), (90, "90 (experimental)"), (120, "120 (experimental)"), (144, "144 (experimental)"), (180, "180 (experimental)")];
        vec![
            choice("Window", Key::DisplayMode, &["Original placement", "Window", "Full screen"]),
            item("Output resolution", Kind::TextChoice(Text::RenderMode, &MODES, MODE_NAMES.into_iter().zip(MODE_SIZES).map(tagged).collect())),
            item("This display", Kind::Live(Live::Display)),
            item("Frame-rate target", Kind::Choice(Key::TargetFps, fps.to_vec())),
            choice("VSync", Key::Vsync, ON_OFF),
        ]
    }
    fn advanced_page(&self) -> Vec<Item> {
        vec![
            item("Renderer", Kind::Live(Live::Renderer)),
            item("Window", Kind::Live(Live::Window)),
            item("Output (game frame)", Kind::Live(Live::Frame)),
            item("3D resolution", Kind::Live(Live::Scene)),
            item("3D scale", Kind::Live(Live::Scale)),
            item("Upscaling now", Kind::Live(Live::Upscaler)),
            item("GPU frame time", Kind::Live(Live::Gpu)),
            choice("FPS counter", Key::FpsOverlay, &["Off", "Compact", "Advanced"]),
            choice("Counter position", Key::OverlayCorner, &["Top left", "Top right", "Bottom left", "Bottom right"]),
            choice("Advanced telemetry", Key::Telemetry, ON_OFF),
            range("Menu and overlay size", Key::UiScale, [75, 200, 25], "%"),
            range("Safe area", Key::SafeArea, [0, 10, 1], "%"),
        ]
    }
    fn controls_page(&self) -> Vec<Item> {
        let names = ["Attack", "Dash", "Target", "Noble Phantasm", "Camera"];
        let mut page: Vec<_> = names.into_iter().enumerate().map(|(a, name)| info(name, binding_text(&self.bindings, a))).collect();
        page.push(info("Move", if self.bindings.pad_move_stick != 0 { "WASD / arrows  /  right stick, d-pad" } else { "WASD / arrows  /  left stick, d-pad" }));
        page.push(choice("Virtual touch pointer", Key::TouchEnabled, ON_OFF));
        page.push(choice(if self.trigger_bound { "Hold LT (bound by the game)" } else { "Hold LT: pointer" }, Key::TouchHoldLt, ON_OFF));
        page.push(choice(if self.back_bound { "Back (bound by the game)" } else { "Back: pointer mode" }, Key::TouchToggleBack, ON_OFF));
        page.push(range("Pointer speed", Key::TouchSpeed, [1, 10, 1], ""));
        page.push(range("Pointer dead zone", Key::TouchDeadzone, [5, 40, 5], "%"));
        page.push(choice(if self.start_bound { "Start (bound by the game)" } else { "Start opens this menu" }, Key::MenuOnStart, ON_OFF));
        page
    }
    fn general_page(&self) -> Vec<Item> {
        let mut page = vec![
            item("Language", Kind::TextChoice(Text::Language, &["ja", "en"], vec!["Japanese".into(), "English (installed pack)".into()])),
            range("Volume", Key::Volume, [0, 100, 5], "%"),
            choice("Sound", Key::Sound, ON_OFF),
            info("Platform", &self.platform),
            info("Build", &self.build),
            info("Settings file", if self.ini.is_empty() { b"(not saved: no settings file)" } else { &self.ini[..] }),
            info("Menu keys", if self.menu_key.is_some() { "F1 / Start: menu   F2: FPS counter" } else { "Start: menu" }),
        ];
        let action = |label: Cow<'static, [u8]>, returns, armed| Item { label, kind: Kind::Action { returns, armed } };
        if self.host.returns() {
            page.push(if self.host.can_return() {
                let label: &[u8] = if self.return_armed { b"Return to the main menu now?" } else { b"Return to main menu" };
                action(label.into(), true, self.return_armed)
            } else {
                info("Main menu", "Return to it from a screen with the game's End Game button (Terminal, map); not during a battle or a transition")
            });
        } else if !self.session_note.is_empty() {
            page.push(info("Main menu", &self.session_note));
        }
        if self.host.quits() {
            page.push(action(if self.quit_armed { b"Quit the game now?".into() } else { self.quit_label.clone().into() }, false, self.quit_armed));
        }
        page
    }

    fn value_text(&self, item: &Item, room: usize) -> Vec<u8> {
        let s = &self.edit;
        let value: Cow<str> = match &item.kind {
            Kind::Choice(key, values) => values.iter().find(|(v, _)| *v == s[*key]).unwrap_or(&values[0]).1.into(),
            Kind::TextChoice(which, texts, names) => names[text_index(*which, texts, s)].as_ref().into(),
            Kind::Range { key: Key::UpscalerSharpness, .. } => match s[Key::UpscalerSharpness] {
                0 => "off".into(),
                10 => "1.0".into(),
                x => format!("0.{x}").into(),
            },
            Kind::Range { key: Key::FsrSharpness, .. } => {
                let x = s[Key::FsrSharpness];
                format!("{}.{} stops{}", x / 10, x % 10, if x != 0 { "" } else { " (sharpest)" }).into()
            }
            Kind::Range { key, unit, .. } => format!("{}{unit}", s[*key]).into(),
            Kind::Preset => preset_of(s).map_or("Custom", |p| PRESETS[p].0).into(),
            Kind::Info(value) => return cut(value.clone(), room),
            Kind::Live(live) => self.live_text(*live).into(),
            Kind::Cards => "choose...".into(),
            Kind::Action { armed, .. } => if *armed { "activate again" } else { "activate twice" }.into(),
        };
        cut(value.into_owned().into(), room)
    }
    /// What the renderer reported for its last present, never a guess.
    fn live_text(&self, live: Live) -> String {
        let (s, t) = (&self.stats, self.target.as_ref());
        let scale = s.scale();
        let none = || "-".to_owned();
        match live {
            Live::Renderer => {
                let api = t.map(|t| text(&t.api)).filter(|a| !a.is_empty()).unwrap_or(&self.renderer);
                let device = t.map(|t| string(&t.device)).filter(|d| !d.is_empty());
                let api = if api.is_empty() { "-".into() } else { String::from_utf8_lossy(api) };
                device.map_or_else(|| api.to_string(), |d| format!("{api}  {d}"))
            }
            Live::Window => t.filter(|t| t.view[0] != 0).map_or_else(none, |t| size(t.view)),
            Live::Frame => if s.render[0] != 0 { size(s.render) } else { none() },
            /* first to last GPU timestamp, idle gaps included */
            Live::Gpu => t.filter(|t| t.gpu_frame_ms > 0.0).map_or_else(none, |t| format!("{:.2} ms", t.gpu_frame_ms)),
            Live::Display => match t.filter(|t| t.display[0] != 0) {
                Some(t) if t.display_hz != 0 => format!("{}, {} Hz", size(t.display), t.display_hz),
                Some(t) => size(t.display),
                None => "not reported by this window system".into(),
            },
            Live::Scene => match () {
                () if s.vp3d[0] != 0 => format!("{} (measured)", size(s.vp3d)),
                () if scale > 0.0 && s.internal[0] != 0 => format!("{} (internal x scale)", size(s.scaled())),
                () => "no 3D scene yet".into(),
            },
            Live::Scale if scale > 0.0 => {
                let by = match s.drs_mode {
                    0 => "the game decides",
                    1 => "native, locked",
                    mode => mode_name(mode),
                };
                format!("{scale:.3}  {by}")
            }
            Live::Scale => none(),
            Live::Upscaler => self.upscaler_text(),
            Live::UpscaleSize => {
                let q = Some(self.edit[Key::UpscalerQuality]).filter(|&q| q <= 5).unwrap_or(0);
                let frame = [if s.render[0] != 0 { s.render[0] } else { 1920 }, if s.render[1] != 0 { s.render[1] } else { 1080 }];
                if q == 0 {
                    return format!("the 3D render scale setting decides ({} frame)", size(frame));
                }
                /* the SDK's own size when the running backend is this choice, else the published ratio */
                let now = Temporal::latest();
                let own = now.state == 1 && now.kind == self.edit[Key::Upscaler] && now.quality == q && now.optimal_scale > 0.0;
                let ratio = if own { now.optimal_scale } else { RATIOS[q as usize] };
                format!("{} -> {}{}", size(frame.map(|n| (n as f32 * ratio).round() as u32)), size(frame), if q == 1 { " (native)" } else { "" })
            }
        }
    }
    fn upscaler_text(&self) -> String {
        let now = Temporal::latest();
        let label = string(&now.label);
        let or = |t: &[u8], other: &str| if text(t).is_empty() { other.to_owned() } else { string(t).into_owned() };
        match self.boot[Key::Upscaler] {
            _ if !self.upscalers_available => "none (OpenGL)".into(),
            FSR1 => "AMD FSR 1 (presented frame)".into(),
            DLSS if now.available & 4 == 0 => format!("the game's TAA (DLSS: {})", or(&now.dlss_reason, "needs an NVIDIA RTX GPU")),
            0 => "off".into(),
            _ => match now.state {
                1 if now.output[0] != 0 => format!("{label}  {} -> {}  {:.2} ms", size(now.render), size(now.output), now.gpu_ms),
                1 => format!("{label} (ready; no 3D scene yet)"),
                2 => format!("the game's TAA ({label}: {})", or(&now.reason, "unavailable")),
                _ => "the game's TAA (no 3D scene yet)".into(),
            },
        }
    }
    /// The temporal upscaler rows apply live on Vulkan; FSR 1, the presentation scaler, is chosen at start, so a change from
    /// or to it needs a restart.
    fn key_class(&self, key: Key) -> u32 {
        let live = matches!(key, Key::Upscaler | Key::UpscalerQuality | Key::UpscalerSharpness) && self.upscalers_available;
        if live && self.edit[Key::Upscaler] != FSR1 && self.boot[Key::Upscaler] != FSR1 { NOW } else { apply_class(key) }
    }
    fn class(&self, item: &Item) -> u32 {
        match item.kind {
            Kind::Choice(key, _) | Kind::Range { key, .. } => self.key_class(key),
            Kind::TextChoice(..) => RESTART,
            _ => NOW,
        }
    }
    /// Its value waits for the next start.
    fn waits(&self, item: &Item) -> bool {
        self.class(item) == RESTART
            && match item.kind {
                Kind::Choice(key, _) | Kind::Range { key, .. } => self.edit[key] != self.boot[key],
                Kind::TextChoice(which, ..) => self.edit.text(which) != self.boot.text(which),
                _ => false,
            }
    }

    /* ---- what the menu does ---- */

    fn cue(&mut self, cue: Cue) {
        self.events.push(Event::Cue(cue));
    }
    fn say(&mut self, status: &'static str) {
        (self.status, self.status_until, self.menu_dirty) = (status, self.now.wrapping_add(6_000_000_000), true);
    }
    /// The values that apply at once are seen at once.
    fn apply_live(&mut self, what: u32) {
        self.events.push(Event::Apply(self.edit, what));
    }
    fn selectable(&self, row: usize) -> bool {
        row == self.items.len() || self.items.get(row).is_some_and(|i| !i.fixed())
    }
    fn visible_rows(&self, l: &Layout) -> usize {
        let px = |n: f32| (n * self.k) as i32;
        if l.row_h <= 0 {
            return 1;
        }
        ((l.button_y - px(8.0) - l.rows_y) / l.row_h).max(1) as usize
    }
    fn follow_row(&mut self) {
        if self.view.contains(&0) || self.k <= 0.0 {
            self.menu_scroll = 0;
            return;
        }
        let l = self.layout();
        let vis = self.visible_rows(&l);
        if self.items.len() <= vis {
            self.menu_scroll = 0;
            return;
        }
        if self.row < self.items.len() {
            if self.row < self.menu_scroll {
                self.menu_scroll = self.row;
            } else if self.row >= self.menu_scroll + vis {
                self.menu_scroll = self.row + 1 - vis;
            }
        }
        self.menu_scroll = self.menu_scroll.min(self.items.len() - vis);
    }
    fn move_row(&mut self, by: i32) {
        let rows = self.items.len() + 1;
        let mut row = self.row;
        for _ in 0..rows {
            row = around(row, by, rows);
            if self.selectable(row) {
                break;
            }
        }
        if row != self.row {
            self.cue(Cue::Move);
        }
        (self.row, self.menu_dirty) = (row, true);
        self.follow_row();
    }
    fn change(&mut self, by: i32) {
        let Some(item) = self.items.get(self.row) else {
            self.button = around(self.button, by, BUTTONS.len());
            self.menu_dirty = true;
            return self.cue(Cue::Move);
        };
        let mut next = self.edit;
        /* the value that changed, or how the change applies */
        let changed = match &item.kind {
            Kind::Info(_) | Kind::Live(_) => return,
            Kind::Cards => return self.open_cards(),
            &Kind::Action { returns, .. } => return self.ask_twice(returns),
            Kind::Choice(key, values) => {
                let at = values.iter().position(|(v, _)| *v == next[*key]).unwrap_or(0);
                next[*key] = values[around(at, by, values.len())].0;
                Ok(*key)
            }
            Kind::TextChoice(which, texts, _) => {
                next.set_text(*which, texts[around(text_index(*which, texts, &next), by, texts.len())].as_bytes());
                Err(RESTART)
            }
            &Kind::Range { key, low, high, step, .. } => {
                if (by < 0 && next[key] <= low) || (by > 0 && next[key] >= high) {
                    return; /* at its bound: nothing changes, no cue */
                }
                next[key] = (i64::from(next[key]) + i64::from(by) * i64::from(step)).clamp(low.into(), high.into()) as u32;
                Ok(key)
            }
            Kind::Preset => {
                let at = preset_of(&next).unwrap_or(if by > 0 { PRESETS.len() - 1 } else { 0 });
                for (key, value) in PRESET_KEYS.into_iter().zip(PRESETS[around(at, by, PRESETS.len())].1) {
                    next[key] = value;
                }
                Err(NOW)
            }
        };
        (self.edit, self.menu_dirty) = (next, true);
        self.cue(Cue::Change);
        let class = changed.map_or_else(|class| class, |key| self.key_class(key));
        if class != RESTART {
            self.apply_live(class);
        }
        if matches!(changed, Ok(Key::RenderScale | Key::Upscaler | Key::UpscalerQuality)) {
            self.build_page(); /* rows that depend on it */
        }
    }
    fn ask_twice(&mut self, returns: bool) {
        self.cue(Cue::Confirm);
        if returns && self.return_armed {
            self.close(false);
            return self.events.push(Event::ReturnToMenu);
        }
        let quit = !returns && self.quit_armed;
        (self.return_armed, self.quit_armed) = (returns, !returns && !quit);
        self.say(match () {
            () if returns => "Activate again: the game's own End Game follows. It saves your progress and ends the session; the main menu comes back.",
            () if quit => "Closing the game...",
            () => "Activate again to close the game. The game saves at its own save points (registration, summons, quest results).",
        });
        if quit {
            self.events.push(Event::Quit);
        }
        self.build_page();
    }
    /// Takes back a pending question.
    fn withdraw(&mut self) {
        (self.quit_armed, self.return_armed, self.status_until, self.menu_dirty) = (false, false, 0, true);
        self.build_page();
        self.cue(Cue::Cancel);
    }
    fn armed(&self) -> bool {
        self.quit_armed || self.return_armed
    }
    /// Values that were not saved are dropped and their previews taken back, unless `keep`.
    fn close(&mut self, keep: bool) {
        if !keep {
            let display = self.edit[Key::DisplayMode] != self.saved[Key::DisplayMode];
            self.edit = self.saved;
            self.apply_live(if display { DISPLAY } else { NOW });
        }
        if self.open {
            self.cue(Cue::Close);
        }
        (self.open, self.quit_armed, self.return_armed, self.menu_dirty) = (false, false, false, true);
    }
    fn press(&mut self, button: usize) {
        match button {
            APPLY => self.save(),
            CANCEL => self.close(false),
            DEFAULTS => {
                let default = Settings::default();
                for item in &self.items {
                    match item.kind {
                        Kind::Choice(key, _) | Kind::Range { key, .. } => self.edit[key] = default[key],
                        Kind::TextChoice(which, ..) => self.edit.set_text(which, default.text(which)),
                        Kind::Preset => PRESET_KEYS.iter().for_each(|&key| self.edit[key] = default[key]),
                        _ => {}
                    }
                }
                self.cue(Cue::Confirm);
                self.apply_live(DISPLAY);
                self.say(if self.external { "Defaults of this page (not saved yet: Confirm)." } else { "Defaults of this page (not saved yet: Apply)." });
            }
            _ => {}
        }
        self.menu_dirty = true;
    }
    fn save(&mut self) {
        /* the upscaler rows that already apply do not wait for a restart */
        let mut waiting = self.edit;
        if self.key_class(Key::Upscaler) == NOW {
            for key in [Key::Upscaler, Key::UpscalerQuality, Key::UpscalerSharpness] {
                waiting[key] = self.boot[key];
            }
        }
        let restart = self.boot.restart_differs(&waiting);
        let [ini, cfg] = [&self.ini, &self.cfg].map(|p| Some(&p[..]).filter(|p| !p.is_empty()));
        let nowhere = ini.is_none() && cfg.is_none();
        if !nowhere && !self.edit.save(Some(&self.saved), ini, cfg) {
            self.counters.save_errors += 1;
            self.cue(Cue::Error);
            return self.say("Could not save the settings file (the values stay for this session).");
        }
        self.cue(Cue::Confirm);
        self.counters.saves += 1;
        self.saved = self.edit;
        self.say(match () {
            () if nowhere => "Applied for this session (no settings file).",
            () if restart => "Saved. Values marked RESTART take effect at the next start.",
            () => "Saved.",
        });
        /* the game's own option window closes once its choice is made, unless it has to say that a value waits */
        if self.external && !restart {
            self.close(true);
        }
    }
    fn activate(&mut self) {
        if self.row >= self.items.len() { self.press(self.button) } else { self.change(1) }
    }
    fn first_row(&mut self) {
        self.row = (0..self.items.len()).find(|&r| self.selectable(r)).unwrap_or(self.items.len());
        self.follow_row();
        self.menu_dirty = true;
    }
    fn turn_to(&mut self, tab: usize) {
        if tab != self.tab {
            self.cue(Cue::Move);
        }
        (self.tab, self.quit_armed, self.return_armed, self.menu_scroll) = (tab, false, false, 0);
        self.build_page();
        self.first_row();
    }
    fn turn(&mut self, by: i32) {
        self.turn_to(around(self.tab, by, TABS.len()));
    }
    fn open_menu(&mut self) {
        if self.open {
            return;
        }
        self.cue(Cue::Open);
        (self.open, self.quit_armed, self.return_armed, self.edit, self.button, self.menu_scroll) = (true, false, false, self.saved, APPLY, 0);
        self.build_page();
        self.first_row();
        self.counters.menu_opens += 1;
        if self.touch_down {
            let [x, y] = self.touch.map(|t| (t * 65535.0) as u16);
            self.events.push(Event::Touch(Pointer { kind: POINTER_UP, x, y }));
        }
        self.events.push(Event::ReleaseInput);
        (self.touch_down, self.pointer_mode, self.real_down) = (false, false, false);
        _ = self.focus.stop();
    }

    /* ---- the screen of the cards ---- */

    fn has_cards(&self) -> bool {
        !self.no_layers && card_box::connected()
    }
    fn open_cards(&mut self) {
        let cards = self.has_cards().then(Cards::open).flatten();
        if cards.is_none() {
            self.cue(Cue::Error);
            let why = "Your cards can be chosen here once you play with your Master.";
            return if self.open { self.say(why) } else { self.toast(why) };
        }
        if self.open {
            self.close(false);
        } else {
            self.open_menu(); /* the game lets go of what it holds */
            self.open = false;
        }
        self.events.retain(|e| !matches!(e, Event::Cue(_)));
        (self.cards, self.toast_until) = (cards.map(Box::new), 0);
    }
    /// After the screen of the cards was used.
    fn after_cards(&mut self) {
        let Some(cards) = &mut self.cards else { return };
        self.events.extend(cards.cues.drain(..).map(Event::Cue));
        if cards.closed {
            let farewell = cards.farewell();
            self.cards = None;
            if let Some(text) = farewell {
                self.toast(text);
                self.reload = Reload::Wait(self.now.wrapping_add(200_000_000), self.now.wrapping_add(2_500_000_000));
            }
        }
    }
    /// Presses the deck's button like a finger, where the game shows it and nothing is over it.
    fn step_reload(&mut self) {
        let send = |to: &mut Self, kind, [x, y]: [f32; 2]| {
            let part = |n: f32, of: f32| ((n / of).clamp(0.0, 1.0) * 65535.0 + 0.5) as u16;
            to.events.push(Event::Touch(Pointer { kind, x: part(x, SCREEN[0]), y: part(y, SCREEN[1]) }));
        };
        match self.reload {
            Reload::No => return,
            Reload::Down(since, at) if self.now.wrapping_sub(since) >= 120_000_000 => {
                send(self, POINTER_UP, at);
                self.reload = Reload::No;
            }
            Reload::Down(..) => {}
            Reload::Wait(_, until) if self.now >= until || self.open || self.cards.is_some() => self.reload = Reload::No,
            Reload::Wait(from, _) if self.now >= from && !self.touch_down && !self.real_down => {
                if let Some(at) = self.focus.deck() {
                    send(self, POINTER_DOWN, at);
                    self.reload = Reload::Down(self.now, at);
                    self.toast("Load Deck: the game reads your cards.");
                }
            }
            Reload::Wait(..) => {}
        }
        if self.reload == Reload::No && self.pad_ns == 0 {
            self.focus.see(None); /* nobody asks for the places any more */
        }
    }
    fn toast(&mut self, text: impl Into<String>) {
        (self.toast_text, self.toast_until, self.toast_drawn) = (text.into().into(), self.now.wrapping_add(6_000_000_000), false);
    }

    /* ---- input: true when the overlay used it ---- */

    fn key(&mut self, kind: u32, code: u32) -> bool {
        if matches!(kind, FOCUS_LOST | FOCUS_GAINED) {
            return false; /* the game's focus state stays its own */
        }
        let down = kind == KEY_DOWN;
        if down {
            self.by_pad = Some(false);
        }
        if let Some(cards) = &mut self.cards {
            if down {
                cards.key(if self.menu_key == Some(code) { key::ESCAPE } else { code });
                self.after_cards();
            }
            return true;
        }
        if down && self.cards_key == Some(code) && self.has_cards() {
            self.open_cards();
            return true;
        }
        if down && self.menu_key == Some(code) {
            if self.open { self.close(false) } else { self.open_menu() }
            return true;
        }
        if down && !self.open && self.fps_key == Some(code) {
            /* the next counter, and only that value is saved */
            let before = self.saved;
            let next = (before[Key::FpsOverlay] + 1) % 3;
            (self.edit[Key::FpsOverlay], self.saved[Key::FpsOverlay]) = (next, next);
            if !self.ini.is_empty() && !self.saved.save(Some(&before), Some(&self.ini), None) {
                self.counters.save_errors += 1;
            }
            return true;
        }
        if self.open && down {
            self.pad_input = false;
            match code {
                key::ESCAPE if self.armed() => self.withdraw(),
                key::ESCAPE => self.close(false),
                key::UP => self.move_row(-1),
                key::DOWN => self.move_row(1),
                key::LEFT => self.change(-1),
                key::RIGHT => self.change(1),
                key::ENTER | key::KP_ENTER | key::SPACE => self.activate(),
                key::TAB | key::PAGE_DOWN => self.turn(1),
                key::PAGE_UP => self.turn(-1),
                _ => {}
            }
            return true;
        }
        self.open /* the game sees no key meanwhile */
    }
    fn layout(&self) -> Layout {
        let k = self.k;
        let px = |n: f32| (n * k) as i32;
        let [view_w, view_h] = self.view;
        let (w, h) = ((view_w as f32 * 0.94).min(860.0 * k) as i32, (view_h as f32 * 0.94).min(600.0 * k) as i32);
        let (pad, tab_h, button_h, button_w) = (px(18.0), px(40.0), px(34.0), px(150.0));
        let inside = w - 2 * pad;
        let label_w = inside * 45 / 100;
        let foot_y = h - pad - px(18.0);
        let tab_y = pad + px(30.0);
        Layout {
            x: (view_w as i32 - w) / 2,
            y: (view_h as i32 - h) / 2,
            w,
            h,
            pad,
            tab_y,
            tab_w: inside / TABS.len() as i32,
            tab_h,
            row_h: px(28.0),
            rows_y: tab_y + tab_h + px(10.0),
            value_x: pad + label_w,
            value_w: inside - label_w,
            button_y: foot_y - px(8.0) - button_h,
            button_w,
            button_h,
            button_step: button_w + px(12.0),
            foot_y,
        }
    }
    fn pointer(&mut self, e: Pointer) -> bool {
        if let Some(cards) = &mut self.cards {
            cards.pointer(e);
            self.after_cards();
            return true;
        }
        if !self.open {
            match e.kind {
                POINTER_DOWN => {
                    self.real_down = true;
                    self.focus.shown = false; /* the player has a finger, or a mouse */
                }
                POINTER_UP | POINTER_RESET => self.real_down = false,
                _ => {}
            }
            return false;
        }
        if e.kind != POINTER_DOWN || self.view.contains(&0) {
            return true;
        }
        let l = self.layout();
        let [x, y] = e.pixel(self.view);
        let (x, y) = (x - l.x, y - l.y);
        if x < 0 || y < 0 || x >= l.w || y >= l.h {
            self.close(false);
        } else if (l.tab_y..l.tab_y + l.tab_h).contains(&y) && (l.pad..l.w - l.pad).contains(&x) {
            self.turn_to(((x - l.pad) / l.tab_w) as usize % TABS.len());
        } else if (l.button_y..l.button_y + l.button_h).contains(&y) {
            let hit = (0..BUTTONS.len()).find(|&b| {
                let left = l.pad + b as i32 * l.button_step;
                (left..left + l.button_w).contains(&x)
            });
            if let Some(b) = hit {
                (self.row, self.button) = (self.items.len(), b);
                self.press(b);
            }
        } else if y >= l.rows_y && l.row_h > 0 {
            let slot = ((y - l.rows_y) / l.row_h) as usize;
            let vis = self.visible_rows(&l);
            let row = self.menu_scroll + slot;
            if slot < vis && row < self.items.len() && self.selectable(row) {
                (self.row, self.menu_dirty) = (row, true);
                /* the left third of the value steps back, the rest and the label forward */
                self.change(if (l.value_x..l.value_x + l.value_w / 3).contains(&x) { -1 } else { 1 });
            }
        }
        true
    }
    fn send_touch(&mut self, kind: u32) {
        let [x, y] = self.touch.map(|t| (t * 65535.0 + 0.5) as u16);
        self.events.push(Event::Touch(Pointer { kind, x, y }));
    }
    /// What the game gets of the gamepad. None: a neutral one.
    fn pad(&mut self, now: u64, pad: &Pad) -> Option<Pad> {
        self.now = now;
        let dt = if self.pad_ns != 0 && now > self.pad_ns { ((now - self.pad_ns) as f32 / 1e9).min(0.1) } else { 0.0 };
        self.pad_ns = now;
        let trigger = pad.left_trigger >= 0.5;
        let right_trigger = pad.right_trigger >= 0.5;
        let held = pad.buttons
            | if trigger { pad::LEFT_TRIGGER } else { 0 }
            | if right_trigger { pad::RIGHT_TRIGGER } else { 0 };
        let pressed = held & !self.pad_before;
        self.pad_before = held;
        self.suppress &= pad.buttons;
        self.pad_there = pad.connected != 0;
        if self.pad_there && (held != 0 || pad.right_trigger >= 0.5 || [pad.left_x, pad.left_y, pad.right_x, pad.right_y].iter().any(|n| n.abs() > 0.5)) {
            self.by_pad = Some(true);
        }
        if let Some(cards) = &mut self.cards {
            cards.pad(now, pad, pressed);
            self.after_cards();
            if self.cards.is_none() {
                self.suppress |= pad.buttons;
            }
        } else if self.open {
            self.pad_in_menu(now, pad, pressed & !pad::RIGHT_TRIGGER);
        } else if pressed & pad::START != 0 && self.edit[Key::MenuOnStart] != 0 && !self.start_bound {
            self.open_menu();
            self.repeat = Repeat::default();
        } else {
            return self.pad_in_game(pad, held & !pad::RIGHT_TRIGGER, pressed & !pad::RIGHT_TRIGGER, trigger, dt).map(|p| Pad { buttons: p.buttons & !self.suppress, ..p });
        }
        self.counters.pad_frames_held_back += 1;
        None
    }
    fn pad_in_menu(&mut self, now: u64, pad: &Pad, pressed: u32) {
        if pressed != 0 {
            self.pad_input = true;
        }
        if pressed & pad::B != 0 && self.armed() {
            self.withdraw();
            self.suppress |= pad.buttons;
            return;
        }
        if pressed & (pad::B | pad::START) != 0 {
            self.close(false);
            self.suppress |= pad.buttons;
            return;
        }
        if pressed & pad::A != 0 {
            self.activate();
        }
        if pressed & pad::Y != 0 {
            self.press(APPLY);
        }
        if pressed & pad::X != 0 {
            self.press(DEFAULTS);
        }
        if pressed & pad::LEFT_SHOULDER != 0 {
            self.turn(-1);
        }
        if pressed & pad::RIGHT_SHOULDER != 0 {
            self.turn(1);
        }
        match self.repeat.step(now, pad.direction(), 110_000_000) {
            Some(Direction::Up) => self.move_row(-1),
            Some(Direction::Down) => self.move_row(1),
            Some(Direction::Left) => self.change(-1),
            Some(Direction::Right) => self.change(1),
            None => {}
        }
        if !self.open {
            self.suppress |= pad.buttons; /* closed by a button of this frame */
        }
    }
    /// The virtual touch pointer.
    fn pad_in_game(&mut self, pad: &Pad, held: u32, pressed: u32, trigger: bool, dt: f32) -> Option<Pad> {
        if self.edit[Key::TouchEnabled] == 0 || self.no_layers {
            self.end_touch(pad);
            self.pointer_mode = false;
            return Some(*pad);
        }
        let mut game = *pad;
        #[cfg(fgo_ps5)]
        if self.touch_pad(dt) {
            /* in the menus a button or the stick takes over from the finger at once, and the frame is back */
            let buttons = self.focus.ready() && (pressed != 0 || pad.direction().is_some()) && !self.clicked;
            if !buttons {
                self.let_go();
                self.focus.shown = false;
                self.suppress &= !pad::A;
                return Some(game);
            }
            self.shown = 0.0;
            self.landed = self.finger.map_or(self.landed, |(_, at)| at);
        }
        if pressed & pad::BACK != 0 && self.edit[Key::TouchToggleBack] != 0 && !self.back_bound {
            self.pointer_mode = !self.pointer_mode;
            if !self.pointer_mode {
                self.suppress |= pad.buttons;
            }
        } else if self.pointer_mode && pressed & pad::B != 0 {
            self.pointer_mode = false;
            self.suppress |= pad.buttons;
        }
        let hold = self.edit[Key::TouchHoldLt] != 0 && !self.trigger_bound && trigger;
        if !self.pointer_mode && !hold {
            if self.focus.ready() && !self.real_down {
                self.pad_in_places(pad, pressed, dt);
                self.counters.pad_frames_held_back += 1;
                return Some(Pad { connected: pad.connected, ..Pad::default() });
            }
            self.end_touch(pad);
            return Some(game);
        }
        self.let_go();
        let dead = self.edit[Key::TouchDeadzone] as f32 / 100.0;
        let mut by = [0.0; 2];
        if self.pointer_mode {
            for stick in [[pad.left_x, pad.left_y], [pad.right_x, pad.right_y]] {
                let [x, y] = shaped(stick, dead);
                by = [by[0] + x, by[1] + y];
            }
            for (button, axis, step) in [(pad::LEFT, 0, -0.25), (pad::RIGHT, 0, 0.25), (pad::UP, 1, 0.25), (pad::DOWN, 1, -0.25)] {
                if held & button != 0 {
                    by[axis] += step;
                }
            }
            self.counters.pad_frames_held_back += 1;
        } else {
            /* the stick the game does not move with; A touches meanwhile */
            game.buttons &= !pad::A;
            if self.bindings.pad_move_stick == 0 {
                by = shaped([pad.right_x, pad.right_y], dead);
                (game.right_x, game.right_y) = (0.0, 0.0);
            } else {
                by = shaped([pad.left_x, pad.left_y], dead);
                (game.left_x, game.left_y) = (0.0, 0.0);
            }
        }
        let heights_per_s = 0.3 + 0.17 * (self.edit[Key::TouchSpeed].wrapping_sub(1)) as f32;
        let aspect = if self.view.contains(&0) { 9.0 / 16.0 } else { self.view[1] as f32 / self.view[0] as f32 };
        let old = self.touch;
        self.touch = [(old[0] + by[0] * heights_per_s * dt * aspect).clamp(0.0, 1.0), (old[1] - by[1] * heights_per_s * dt).clamp(0.0, 1.0)];
        let a = pad.buttons & pad::A != 0;
        if a && !self.touch_down && !self.real_down {
            self.send_touch(POINTER_DOWN);
            self.touch_down = true;
            self.counters.touch_taps += 1;
        } else if !a && self.touch_down {
            self.send_touch(POINTER_UP);
            self.touch_down = false;
        } else if self.touch_down && self.touch != old {
            self.send_touch(POINTER_MOVE);
            self.counters.touch_moves += 1;
        }
        (!self.pointer_mode).then_some(game)
    }
    /// The console's touch pad as that of a laptop: a finger moves the pointer, a press on the pad touches. True while it does.
    #[cfg(fgo_ps5)]
    fn touch_pad(&mut self, dt: f32) -> bool {
        /// `fgo_ps4_touch`
        #[repr(C)]
        #[derive(Default)]
        struct Touch {
            fingers: u32,
            click: u32,
            x: [u16; 2],
            y: [u16; 2],
            id: [u8; 2],
        }
        unsafe extern "C" {
            fn fgo_gamepad_ps4_touch(out: *mut Touch) -> i32;
        }
        let mut t = Touch::default();
        // SAFETY: room for the answer.
        if unsafe { fgo_gamepad_ps4_touch(&mut t) } == 0 {
            return false;
        }
        let finger = (t.fingers != 0).then(|| (t.id[0], [f32::from(t.x[0]), f32::from(t.y[0])]));
        let click = t.click != 0;
        let old = self.touch;
        if let (Some((id, now)), Some((same, before))) = (finger, self.finger)
            && id == same
        {
            const MEANT: f32 = 120.0;
            let far = (now[0] - self.landed[0]).hypot(now[1] - self.landed[1]);
            if self.focus.ready() && self.focus.shown && !click && far < MEANT {
                self.finger = finger;
                return false;
            }
            /* 1920 steps over the pad's width; the speed setting counts here as well */
            let speed = (0.6 + 0.2 * self.edit[Key::TouchSpeed] as f32) / 1920.0;
            let aspect = if self.view.contains(&0) { 16.0 / 9.0 } else { self.view[0] as f32 / self.view[1] as f32 };
            self.touch = [(old[0] + (now[0] - before[0]) * speed).clamp(0.0, 1.0), (old[1] + (now[1] - before[1]) * speed * aspect).clamp(0.0, 1.0)];
        } else if let Some((_, now)) = finger {
            self.landed = now;
        }
        self.finger = finger;
        if self.touch != old || click {
            self.shown = 3.0;
        } else if finger.is_none() {
            self.shown = (self.shown - dt).max(0.0);
        }
        if click && !self.touch_down && !self.real_down {
            self.send_touch(POINTER_DOWN);
            (self.touch_down, self.clicked) = (true, true);
            self.counters.touch_taps += 1;
        } else if !click && self.clicked {
            self.send_touch(POINTER_UP);
            (self.touch_down, self.clicked) = (false, false);
        } else if self.touch_down && self.touch != old {
            self.send_touch(POINTER_MOVE);
            self.counters.touch_moves += 1;
        }
        self.shown > 0.0
    }
    #[cfg(fgo_ps5)]
    fn pointer_shown(&self) -> bool {
        self.shown > 0.0
    }
    #[cfg(not(fgo_ps5))]
    fn pointer_shown(&self) -> bool {
        false
    }
    /// The menus of the game: from button to button.
    fn pad_in_places(&mut self, pad: &Pad, pressed: u32, dt: f32) {
        self.end_touch(&Pad::default());
        let stick = pad.right_y;
        let ask = Asked {
            way: self.ways.step(self.now, pad.direction(), 130_000_000),
            press: pressed & pad::A != 0,
            held: pad.buttons & pad::A != 0,
            back: pressed & pad::B != 0,
            side: i32::from(pressed & pad::RIGHT_SHOULDER != 0) - i32::from(pressed & pad::LEFT_SHOULDER != 0),
            scroll: if stick.abs() > 0.3 { stick } else { 0.0 },
            seconds: dt,
        };
        let finger = self.focus.step(ask);
        self.follow(finger);
    }
    fn let_go(&mut self) {
        let finger = self.focus.stop();
        self.follow(finger);
    }
    fn follow(&mut self, finger: Option<Finger>) {
        let Some(finger) = finger else { return };
        let (kind, [x, y]) = match finger {
            Finger::Down(at) => (POINTER_DOWN, at),
            Finger::Move(at) => (POINTER_MOVE, at),
            Finger::Up(at) => (POINTER_UP, at),
        };
        self.touch = [(x / SCREEN[0]).clamp(0.0, 1.0), (y / SCREEN[1]).clamp(0.0, 1.0)];
        self.counters.touch_taps += u64::from(kind == POINTER_DOWN);
        self.counters.touch_moves += u64::from(kind == POINTER_MOVE);
        self.send_touch(kind);
    }
    /// The gamepad goes from button to button here: the places are wanted.
    pub fn wants_places(&self) -> bool {
        !self.no_layers && (self.pad_ns != 0 && self.edit[Key::TouchEnabled] != 0 || self.reload != Reload::No)
    }
    /// Where the game's menus can be touched now; None outside them.
    pub fn set_places(&mut self, places: Option<&[Place]>) {
        self.focus.see(places);
    }
    fn end_touch(&mut self, pad: &Pad) {
        if self.touch_down {
            self.send_touch(POINTER_UP);
            self.touch_down = false;
            self.suppress |= pad.buttons & pad::A;
        }
    }
}

/* ---- drawing ---- */

const GOLD: [u32; 4] = [232, 196, 120, 255];
const TEXT: [u32; 4] = [236, 236, 242, 255];
const DIM: [u32; 4] = [160, 164, 178, 255];
fn col([r, g, b, a]: [u32; 4]) -> u32 {
    rgba(r, g, b, a)
}
/// (a - b) of two moments, in milliseconds.
fn ms(a: u64, b: u64) -> f32 {
    a.wrapping_sub(b) as f32 / 1e6
}
impl Overlay {
    fn advanced(&self) -> bool {
        self.edit[Key::FpsOverlay] == 2 && self.edit[Key::Telemetry] != 0
    }
    fn draw_menu(&mut self) {
        let (l, k) = (self.layout(), self.k);
        if l.w <= 0 || l.h <= 0 {
            return;
        }
        self.follow_row();
        let px = |n: f32| (n * k) as i32;
        /* the canvas is filled apart from the rest of the overlay, which the rows read */
        let mut menu = std::mem::take(&mut self.menu);
        let mut c = menu.start(l.w, l.h);
        let font = &self.font;
        let line = font.cell_h;
        c.round(c.all(), 14.0 * k, col([14, 16, 28, 236]));
        c.frame(c.all(), 14.0 * k, (1.5 * k).max(1.0), col([232, 196, 120, 200]));
        c.text_shadow(font, l.pad, l.pad, "Project Chaldea  -  Settings", col(GOLD));
        for (t, name) in TABS.iter().enumerate() {
            let (x, on) = (l.pad + t as i32 * l.tab_w, t == self.tab);
            c.round(rect(x + 2, l.tab_y, l.tab_w - 4, l.tab_h), 8.0 * k, col(if on { [60, 72, 120, 240] } else { [34, 38, 58, 220] }));
            if on {
                c.fill(rect(x + px(10.0), l.tab_y + l.tab_h - px(4.0), l.tab_w - px(20.0), px(3.0).max(1)), col(GOLD));
            }
            c.text(font, x + (l.tab_w - font.width(name)) / 2, l.tab_y + (l.tab_h - line) / 2, name, col(if on { TEXT } else { DIM }));
        }
        let vis = self.visible_rows(&l);
        let end = (self.menu_scroll + vis).min(self.items.len());
        for (slot, i) in (self.menu_scroll..end).enumerate() {
            let item = &self.items[i];
            let y = l.rows_y + slot as i32 * l.row_h;
            if y + l.row_h > l.button_y - px(8.0) {
                break;
            }
            let on = i == self.row;
            if on {
                c.round(rect(l.pad - px(6.0), y, l.w - 2 * l.pad + px(12.0), l.row_h), 6.0 * k, col([70, 90, 160, 170]));
            }
            let y = y + (l.row_h - line) / 2;
            c.text(font, l.pad, y, &item.label, col(if item.fixed() { DIM } else { TEXT }));
            let value = self.value_text(item, 128);
            if item.fixed() {
                c.text(font, l.value_x, y, value, col(DIM));
                continue;
            }
            c.text(font, l.value_x, y, [&[LEFT, b' '], &value[..], &[b' ', RIGHT]].concat(), col(if on { TEXT } else { [200, 204, 216, 255] }));
            let waits = self.waits(item);
            let tag = match self.class(item) {
                RESTART if waits => "RESTART",
                RESTART => "restart",
                DISPLAY => "window",
                _ => "live",
            };
            c.text(font, l.w - l.pad - font.width(tag), y, tag, col(if waits { [255, 170, 80, 255] } else { [120, 126, 146, 255] }));
        }
        for (b, name) in BUTTONS.iter().enumerate() {
            let (x, on) = (l.pad + b as i32 * l.button_step, self.row == self.items.len() && self.button == b);
            c.round(rect(x, l.button_y, l.button_w, l.button_h), 8.0 * k, col(if on { [96, 150, 255, 255] } else { [44, 50, 76, 230] }));
            c.text(font, x + (l.button_w - font.width(name)) / 2, l.button_y + (l.button_h - line) / 2, name, col(TEXT));
        }
        let status = self.current_status();
        let help = "Pad: A change  LB/RB page  Y apply  B close    Keys: arrows  Enter  Tab  Esc";
        c.text(font, l.pad, l.foot_y, status.unwrap_or(help), col(if status.is_some() { GOLD } else { DIM }));
        self.menu = menu;
    }
    fn current_status(&self) -> Option<&'static str> {
        (!self.status.is_empty() && self.now < self.status_until).then_some(self.status)
    }
    /// Of the last 120 presents.
    fn measure(&mut self) {
        let newest: Vec<_> = self.ring.iter().rev().take(121).collect();
        let mut intervals: Vec<_> = newest.windows(2).map(|w| ms(w[0].0, w[1].0)).collect();
        let n = intervals.len();
        if n == 0 {
            return;
        }
        let mut work: Vec<_> = newest[..n].iter().map(|p| p.1).collect();
        self.average = (intervals.iter().map(|&i| f64::from(i)).sum::<f64>() / n as f64) as f32;
        intervals.sort_by(f32::total_cmp);
        work.sort_by(f32::total_cmp);
        self.percentiles = [n / 2, n * 95 / 100, n * 99 / 100].map(|i| intervals[i]);
        self.work_p50 = work[n / 2];
    }
    fn counter_lines(&self) -> Vec<String> {
        let (s, t) = (&self.stats, self.target.as_ref());
        let [shown, rendered, simulated] = self.rates;
        if !self.advanced() {
            return vec![format!("{shown:.0} FPS  {:.1} ms", if shown > 0.5 { 1000.0 / shown } else { 0.0 })];
        }
        let known = |t: Option<Cow<str>>| t.filter(|t| !t.is_empty()).map_or("?".to_owned(), Cow::into_owned);
        let [p50, p95, p99] = self.percentiles;
        let gpu = match () {
            () if s.gpu_busy_ms > 0.0 => format!("busy {:.1} ms (span {:.1})", s.gpu_busy_ms, s.gpu_span_ms),
            () if self.gpu_ms >= 0.0 => format!("span {:.1} ms", self.gpu_ms),
            () => "n/a".into(),
        };
        let scale = s.scale();
        let shown_scale = if scale > 0.0 { scale } else { 0.0 };
        let scene = ["scene: off", "scene: fixed", "scene: auto", "no 3D yet"][s.drs_branch.min(3) as usize];
        let mut lines = vec![
            format!("{}  {}", known(t.map(|t| string(&t.api))), t.map(|t| string(&t.device)).unwrap_or_default()),
            format!("Presented {shown:6.1} FPS   target {} ({})", s.fps_cap, known(t.map(|t| string(&t.present_mode)))),
            format!("Render    {rendered:6.1} /s   Simulation {simulated:5.1} /s"),
            format!("Frame ms  avg {:.1}  p50 {p50:.1}  p95 {p95:.1}  p99 {p99:.1}", self.average),
            format!("CPU guest p50 {:.1} ms   GPU {gpu}", self.work_p50),
            format!("Output    {}   window {}", size(s.render), size(t.map_or([0; 2], |t| t.view))),
            match () {
                () if s.vp3d[0] != 0 => format!("3D        {} (measured)", size(s.vp3d)),
                () if scale > 0.0 && s.internal[0] != 0 => format!("3D        {} (internal x scale)", size(s.scaled())),
                () => "3D        (no 3D pass yet)".into(),
            },
            match s.drs_mode {
                0 => format!("3D scale  {shown_scale:.3}  original ({scene}{})", if s.drs_branch == 2 { ", its controller" } else { "" }),
                1 => format!("3D scale  {shown_scale:.3}  native, locked ({scene})"),
                mode => format!("3D scale  {shown_scale:.3}  {} @{:.0}: {} ({scene})", mode_name(mode), s.drs_target_fps, reason_name(s.drs_reason)),
            },
        ];
        if scale > 0.0 && scale < 0.999 && s.internal[0] != 0 {
            let [w, h] = s.scaled();
            let from = [if s.vp3d[0] != 0 { s.vp3d[0] } else { w }, if s.vp3d[1] != 0 { s.vp3d[1] } else { h }];
            lines.push(format!("Output {} is upscaled from 3D {}", size(s.render), size(from)));
        }
        let taa = if s.taa != 0 { "on" } else { "off" };
        lines.push(if s.mode_valid != 0 { format!("TAA {taa}   mode {}/{}", s.mode_main, s.mode_sub) } else { format!("TAA {taa}") });
        lines
    }
    fn draw_counter(&mut self) {
        let (font, k) = (&self.font, self.k);
        let (pad, step) = ((8.0 * k) as i32, font.cell_h + (3.0 * k) as i32);
        let w = self.lines.iter().map(|l| font.width(l)).fold(0, i32::max) + 2 * pad;
        let mut c = self.counter.start(w, self.lines.len() as i32 * step - (3.0 * k) as i32 + 2 * pad);
        c.round(c.all(), 6.0 * k, col([0, 0, 0, 196]));
        for (i, line) in (0..).zip(&self.lines) {
            c.text_shadow(font, pad, pad + i * step, line, col(if i == 0 { [140, 255, 160, 255] } else { [236, 236, 236, 255] }));
        }
        self.counters.fps_redraws += 1;
    }
    fn draw_cursor(&mut self, pressed: bool) {
        let k = self.k;
        let w = (40.0 * k) as i32 | 1;
        let (centre, r) = (w as f32 / 2.0, w as f32 / 2.0 - 2.0);
        let mut c = self.cursor.start(w, w);
        c.ring(centre, centre, r, 4.0 * k, col([0, 0, 0, 160]));
        c.ring(centre, centre, r - 1.0 * k, 2.0 * k, col([255, 255, 255, 240]));
        if pressed {
            c.disc(centre, centre, r * 0.45, col([255, 210, 120, 230]));
        } else {
            c.disc(centre, centre, 2.0 * k, col([255, 255, 255, 240]));
        }
        self.cursor_pressed = Some(pressed);
    }
    /// A gold frame around the button that the gamepad is on; under it the finger, while it carries a card.
    fn draw_focus(&mut self, view: [u32; 2], layers: &mut Vec<Layer>) {
        let Some([x0, y0, x1, y1]) = self.focus.frame() else { return };
        let k = self.k;
        let edge = 7.0 * k;
        let by = [view[0] as f32 / SCREEN[0], view[1] as f32 / SCREEN[1]];
        let size = [((x1 - x0) * by[0] + 2.0 * edge) as i32, ((y1 - y0) * by[1] + 2.0 * edge) as i32];
        if std::mem::replace(&mut self.ring_of, size) != size {
            let mut c = self.frame.start(size[0], size[1]);
            let all = c.all();
            c.frame(all, 12.0 * k, 7.0 * k, col([20, 22, 36, 220]));
            c.frame(all, 12.0 * k, 5.0 * k, col([255, 208, 90, 255]));
        }
        layers.extend(self.frame.at((x0 * by[0] - edge) as i32, (y0 * by[1] - edge) as i32));
        if let Some([x, y]) = self.focus.carried() {
            if self.cursor_pressed != Some(true) {
                self.draw_cursor(true);
            }
            let half = self.cursor.w / 2;
            layers.extend(self.cursor.at((x * by[0]) as i32 - half, (y * by[1]) as i32 - half));
        }
    }
    fn draw_toast(&mut self) {
        let (font, k) = (&self.font, self.k);
        let pad = (10.0 * k) as i32;
        let mut c = self.toast.start(font.width(&self.toast_text) + 2 * pad, font.cell_h + 2 * pad);
        c.round(c.all(), 8.0 * k, col([20, 22, 36, 220]));
        c.frame(c.all(), 8.0 * k, 1.5 * k, col([232, 196, 120, 200]));
        c.text(font, pad, pad, &self.toast_text, col([240, 240, 240, 255]));
        self.toast_drawn = true;
    }
    /// Once per present: the statistics in, the pictures to put over the frame out.
    fn present(&mut self, s: &Stats, t: Option<&Target>) -> Vec<Layer> {
        self.now = s.now_ns;
        self.presents_seen += 1;
        self.ring.push_back((s.now_ns, s.work_ms));
        if self.ring.len() > RING {
            self.ring.pop_front();
        }
        self.stats = *s;
        if let Some(t) = t {
            if t.gpu_frame_ms >= 0.0 {
                self.gpu_ms = t.gpu_frame_ms;
            }
            self.target = Some(*t);
        }
        /* the size of everything drawn follows the content rectangle */
        let part = |i: usize| t.map(|t| t.view[i]).filter(|&n| n != 0).unwrap_or(s.render[i]);
        let view @ [view_w, view_h] = [part(0), part(1)];
        let k = (view_h as f32 / 720.0).max(0.6) * self.edit[Key::UiScale] as f32 / 100.0;
        if view != self.view || k != self.k || !self.font.ready() {
            if k != self.k || !self.font.ready() {
                self.font = Font::new(k);
            }
            (self.view, self.k) = (view, k);
            self.follow_row();
            (self.menu_dirty, self.cursor_pressed, self.toast_drawn) = (true, None, false);
            self.counter_drawn.clear();
        }
        self.update_rates(s, t);
        if view.contains(&0) {
            return Vec::new();
        }
        let mode = self.edit[Key::FpsOverlay] * 2 + self.edit[Key::Telemetry];
        if mode != self.counter_mode {
            (self.counter_mode, self.text_due) = (mode, true);
            if self.advanced() {
                self.measure();
            }
        }
        let (right, bottom) = (view_w as i32, view_h as i32);
        let margin = (12.0 * k + self.edit[Key::SafeArea] as f32 / 100.0 * view_w.min(view_h) as f32) as i32;
        let mut layers = Vec::with_capacity(LAYERS);
        self.step_reload();
        if let Some(cards) = &mut self.cards {
            layers.extend(cards.present(s.now_ns, view, k));
        }
        if self.edit[Key::FpsOverlay] != 0 {
            if std::mem::take(&mut self.text_due) {
                self.lines = self.counter_lines().into_iter().map(|l| cut(l.into(), 128)).collect();
                if self.lines != self.counter_drawn {
                    self.draw_counter();
                    self.counter_drawn.clone_from(&self.lines);
                }
            }
            let (corner, c) = (self.edit[Key::OverlayCorner], &self.counter);
            layers.extend(c.at(if corner & 1 != 0 { right - margin - c.w } else { margin }, if corner >= 2 { bottom - margin - c.h } else { margin }));
        }
        /* a start notice, or the menu's key shortly after the start */
        if self.toast_text.is_empty() && self.presents_seen == 180 {
            let start = self.edit[Key::MenuOnStart] != 0 && !self.start_bound;
            let hint = if self.menu_key.is_none() { "Settings: Start" } else if start { "Settings: F1 or Start" } else { "Settings: F1" };
            (self.toast_text, self.toast_until, self.toast_drawn) = (hint.into(), s.now_ns.wrapping_add(5_000_000_000), false);
        }
        if let Some((read, issued)) = card_box::left_out() {
            let how = if cfg!(fgo_ps5) { "" } else { "F3, or " };
            self.toast(format!("{read} of your {issued} cards are in the deck. Choose them: {how}Start then A."));
        }
        if self.toast_until == u64::MAX {
            self.toast_until = s.now_ns.wrapping_add(12_000_000_000);
        }
        if s.now_ns >= self.toast_until {
            self.toast_text.clear();
        } else if !self.toast_text.is_empty() && !self.open && self.cards.is_none() {
            if !self.toast_drawn {
                self.draw_toast();
            }
            layers.extend(self.toast.at((right - self.toast.w) / 2, bottom - margin - self.toast.h - (40.0 * k) as i32));
        }
        if self.open && !self.external {
            if self.status_until != 0 && !self.status.is_empty() && self.now >= self.status_until {
                (self.status_until, self.menu_dirty) = (0, true);
            }
            let l = self.layout();
            if std::mem::take(&mut self.menu_dirty) {
                self.draw_menu();
                self.counters.menu_redraws += 1;
            }
            layers.extend(self.menu.at(l.x, l.y));
        }
        let hold = self.pad_before & pad::LEFT_TRIGGER != 0 && self.edit[Key::TouchHoldLt] != 0 && !self.trigger_bound;
        if !self.open && self.cards.is_none() && self.edit[Key::TouchEnabled] != 0 && (self.pointer_mode || hold || self.pointer_shown()) {
            if self.cursor_pressed != Some(self.touch_down) {
                self.draw_cursor(self.touch_down);
            }
            let at = |i: usize| (self.touch[i] * (view[i] - 1) as f32) as i32 - self.cursor.w / 2;
            layers.extend(self.cursor.at(at(0), at(1)));
        }
        if !self.open && self.cards.is_none() && !self.pointer_mode && !hold && self.edit[Key::TouchEnabled] != 0 {
            self.draw_focus(view, &mut layers);
        }
        if !self.open && self.cards.is_none() && layers.len() < LAYERS {
            let device = if self.by_pad.unwrap_or(self.pad_there) { Device::Pad(Family::now()) } else { Device::Keys };
            let pointing = match () {
                () if self.edit[Key::TouchEnabled] == 0 => Pointing::No,
                () if self.edit[Key::TouchHoldLt] != 0 && !self.trigger_bound => Pointing::Hold,
                () if self.edit[Key::TouchToggleBack] != 0 && !self.back_bound => Pointing::Switch,
                () => Pointing::No,
            };
            layers.extend(self.hints.present(s.now_ns, view, device, &self.bindings, pointing));
        }
        if self.no_layers {
            layers.clear();
        }
        layers
    }
    /// Every half second; the counter's text follows them.
    fn update_rates(&mut self, s: &Stats, t: Option<&Target>) {
        let counts = [t.map_or(0, |t| t.presents), s.render_passes, s.sim_passes];
        match self.rates_from {
            Some((from, before)) if from != 0 => {
                let elapsed = s.now_ns.wrapping_sub(from);
                if elapsed < 500_000_000 {
                    return;
                }
                let seconds = elapsed as f64 / 1e9;
                self.rates = std::array::from_fn(|i| counts[i].wrapping_sub(before[i]) as f64 / seconds);
                if self.advanced() {
                    self.measure();
                }
                self.text_due = true;
            }
            _ => {}
        }
        self.rates_from = Some((s.now_ns, counts));
    }

    /* ---- the menu as data ---- */

    /// A pointer action on the menu the renderer drew (`FGO_MENU_ACT_*`).
    fn action(&mut self, action: c_int, index: c_int, by: c_int) {
        if !self.open {
            return;
        }
        (self.pad_input, self.menu_dirty) = (false, true);
        let index = usize::try_from(index).unwrap_or(usize::MAX);
        match action {
            0 if index < TABS.len() => self.turn_to(index),
            1 if index < self.items.len() && self.selectable(index) => {
                if index != self.row {
                    self.row = index;
                    self.follow_row();
                    if by == 0 {
                        self.cue(Cue::Move);
                    }
                }
                if by != 0 {
                    self.change(if matches!(self.items[index].kind, Kind::Action { .. } | Kind::Cards) { 1 } else { by });
                }
            }
            2 if index < BUTTONS.len() => {
                (self.row, self.button) = (self.items.len(), index);
                self.press(index);
            }
            3 => self.close(false),
            4 if self.armed() => {
                let asked = |i: &Item| matches!(i.kind, Kind::Action { returns, .. } if returns == self.return_armed);
                if let Some(row) = self.items.iter().position(asked) {
                    self.row = row;
                    self.change(1);
                }
            }
            5 if self.armed() => self.withdraw(),
            _ => {}
        }
    }
    /// What the overlay shows, for tests.
    fn describe(&self) -> Vec<u8> {
        let mut out = self.cards.as_ref().map_or("menu closed".into(), |c| c.describe()).into_bytes();
        if self.open {
            out = format!("menu page={} row={}", TABS[self.tab], self.row).into();
            if let Some(item) = self.items.get(self.row) {
                out = [&out[..], b" item=\"", &item.label, b"\" value=\"", &self.value_text(item, 128), b"\""].concat();
            } else {
                out.extend(format!(" button={}", BUTTONS[self.button]).bytes());
            }
        }
        let pointer = if self.pointer_mode { "mode" } else if self.pad_before & pad::LEFT_TRIGGER != 0 { "hold" } else { "off" };
        let [x, y] = self.touch.map(|t| (t * 65535.0) as u32);
        out.extend(format!(" fps_overlay={} pointer={pointer} at=({x},{y}) down={}", self.edit[Key::FpsOverlay], u8::from(self.touch_down)).bytes());
        for line in &self.lines {
            out.extend([b" | ", &line[..]].concat());
        }
        out
    }
}

pub(crate) mod ffi {
    use super::*;
    use crate::{blob::put_text, settings_store::ffi::bytes};
    use std::{
        ffi::{c_char, c_void},
        ptr::null,
        slice,
    };

    type Call = Option<unsafe extern "C" fn(*mut c_void)>;
    /// `fgo_overlay_host`.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Host {
        pub user: *mut c_void,
        pub apply: Option<unsafe extern "C" fn(*mut c_void, *const Settings, u32)>,
        pub touch: Option<unsafe extern "C" fn(*mut c_void, *const Pointer)>,
        pub release_game_input: Call,
        pub quit: Call,
        pub can_return_to_menu: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
        pub return_to_menu: Call,
        pub ui_event: Option<unsafe extern "C" fn(*mut c_void, u32)>,
    }
    impl Host {
        pub fn quits(&self) -> bool {
            self.quit.is_some()
        }
        pub fn returns(&self) -> bool {
            self.return_to_menu.is_some()
        }
        /// Asked while a page is built; the owner only looks at the game's state for it.
        pub fn can_return(&self) -> bool {
            // SAFETY: the owner's callback with its own pointer.
            self.can_return_to_menu.is_some_and(|ask| unsafe { ask(self.user) } != 0)
        }
        fn tell(&self, event: Event) {
            let call = |f: Call| {
                if let Some(f) = f {
                    // SAFETY: as above.
                    unsafe { f(self.user) };
                }
            };
            // SAFETY: as above, with structures that live through the call.
            unsafe {
                match event {
                    Event::Apply(s, what) => _ = self.apply.map(|f| f(self.user, &s, what)),
                    Event::Touch(p) => _ = self.touch.map(|f| f(self.user, &p)),
                    Event::Cue(cue) => _ = self.ui_event.map(|f| f(self.user, cue as u32)),
                    Event::ReleaseInput => call(self.release_game_input),
                    Event::Quit => call(self.quit),
                    Event::ReturnToMenu => call(self.return_to_menu),
                }
            }
        }
    }
    /// `fgo_overlay_desc`.
    #[repr(C)]
    pub struct Desc {
        pub ini_path: *const c_char,
        pub cfg_path: *const c_char,
        pub platform: *const c_char,
        pub build: *const c_char,
        pub notice: *const c_char,
        pub quit_label: *const c_char,
        pub session_note: *const c_char,
        pub bindings: *const Bindings,
        pub upscalers_available: c_int,
        pub initial: Settings,
        pub host: Host,
    }
    /// `fgo_overlay_menu_row`.
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Row {
        pub label: [u8; 96],
        pub value: [u8; 160],
        pub kind: u8,
        pub apply: u8,
        pub restart_changed: u8,
        pub focused: u8,
        pub first: u8,
        pub last: u8,
    }
    const ROWS: usize = 24;
    /// `fgo_overlay_menu_view`.
    #[repr(C)]
    pub struct View {
        pub open: c_int,
        pub tab: c_int,
        pub tabs: c_int,
        pub tab_name: [[u8; 24]; TABS.len()],
        pub row: [Row; ROWS],
        pub rows: c_int,
        pub focus: c_int,
        pub button: [[u8; 24]; BUTTONS.len()],
        pub buttons: c_int,
        pub button_focus: c_int,
        pub confirm: c_int,
        pub confirm_title: [u8; 64],
        pub confirm_body: [u8; 300],
        pub status: [u8; 200],
        pub hints: [u8; 240],
        pub help: [u8; 200],
        pub pad_input: c_int,
    }
    fn fixed<const N: usize>(t: impl AsRef<[u8]>) -> [u8; N] {
        let mut out = [0; N];
        put_text(&mut out, t.as_ref());
        out
    }
    impl View {
        const CLOSED: Self = Self {
            open: 0,
            tab: 0,
            tabs: 0,
            tab_name: [[0; 24]; TABS.len()],
            row: [Row { label: [0; 96], value: [0; 160], kind: 0, apply: 0, restart_changed: 0, focused: 0, first: 0, last: 0 }; ROWS],
            rows: 0,
            focus: 0,
            button: [[0; 24]; BUTTONS.len()],
            buttons: 0,
            button_focus: 0,
            confirm: 0,
            confirm_title: [0; 64],
            confirm_body: [0; 300],
            status: [0; 200],
            hints: [0; 240],
            help: [0; 200],
            pad_input: 0,
        };
        fn of(o: &Overlay) -> Self {
            let mut v = Self::CLOSED;
            if !o.open {
                return v;
            }
            (v.open, v.tab, v.tabs, v.pad_input) = (1, o.tab as c_int, TABS.len() as c_int, o.pad_input.into());
            v.tab_name = TABS.map(fixed);
            for (i, (row, item)) in v.row.iter_mut().zip(&o.items).enumerate() {
                let bound = |hit: fn(u32, u32, u32) -> bool| match item.kind {
                    Kind::Range { key, low, high, .. } => hit(o.edit[key], low, high).into(),
                    _ => 0,
                };
                *row = Row {
                    label: fixed(&item.label),
                    value: fixed(o.value_text(item, 160)),
                    kind: match item.kind {
                        Kind::Info(_) | Kind::Live(_) => 0,
                        Kind::Choice(..) | Kind::TextChoice(..) | Kind::Preset => 1,
                        Kind::Range { .. } => 2,
                        Kind::Action { .. } | Kind::Cards => 3,
                    },
                    apply: o.class(item) as u8,
                    restart_changed: o.waits(item).into(),
                    focused: (i == o.row).into(),
                    first: bound(|x, low, _| x <= low),
                    last: bound(|x, _, high| x >= high),
                };
            }
            v.rows = o.items.len().min(ROWS) as c_int;
            v.focus = (o.row as c_int).min(v.rows);
            v.button = if o.external { ["Confirm", "Cancel", "Reset to Default"] } else { BUTTONS }.map(fixed);
            (v.buttons, v.button_focus) = (BUTTONS.len() as c_int, o.button as c_int);
            if o.armed() {
                let (kind, title, body) = if o.quit_armed {
                    (1, "Quit the game", "Close Project Chaldea? The game saves at its own save points (registration, summons, quest results).")
                } else {
                    (2, "Return to main menu", "The game's own End Game follows: it saves your progress and ends the session, then the main menu comes back.")
                };
                (v.confirm, v.confirm_title, v.confirm_body) = (kind, fixed(title), fixed(body));
            }
            v.status = fixed(o.current_status().unwrap_or_default());
            if let Some(item) = o.items.get(o.row) {
                v.help = fixed(match (&item.kind, o.class(item)) {
                    (Kind::Action { returns: true, .. }, _) => "Ends the session with the game's own End Game and returns to the main menu.",
                    (Kind::Action { .. }, _) => "Closes the game.",
                    (Kind::Cards, _) => "Which cards the machine reads at Load Deck, with their pictures.",
                    (_, RESTART) if o.waits(item) => "Changed: takes effect at the next start of the game.",
                    (_, RESTART) => "Takes effect at the next start of the game.",
                    (_, DISPLAY) => "Applies to the window at once.",
                    _ => "Applies at once.",
                });
            }
            v.hints = fixed(if o.pad_input {
                "D-pad  Select / Change      LB / RB  Page      A  Confirm      Y  Save      X  Defaults      B  Close"
            } else {
                "Arrows  Select / Change      Tab  Page      Enter  Confirm      Esc  Close"
            });
            v
        }
    }

    /// Uses the overlay, then tells its owner what happened: by then nothing here borrows it any more.
    ///
    /// # Safety
    /// `o` is null or an overlay that is not in use on another thread.
    unsafe fn with<R: Default>(o: *mut Overlay, f: impl FnOnce(&mut Overlay) -> R) -> R {
        // SAFETY: the caller's promise.
        let Some(overlay) = (unsafe { o.as_mut() }) else { return R::default() };
        let result = f(overlay);
        let (host, events) = (overlay.host, std::mem::take(&mut overlay.events));
        for event in events {
            host.tell(event);
        }
        result
    }

    /// # Safety
    /// Every function here: an overlay is null or from `fgo_overlay_create`, and used by its owner's thread alone; other
    /// pointers are null or valid as the header says.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_create(d: *const Desc) -> *mut Overlay {
        // SAFETY: the caller's promise.
        let Some(d) = (unsafe { d.as_ref() }) else { return std::ptr::null_mut() };
        // SAFETY: the same.
        let copy = |p, room, other: &str| cut(unsafe { bytes(p) }.unwrap_or(other.as_bytes()).to_vec(), room);
        // SAFETY: the same.
        let bindings = unsafe { d.bindings.as_ref() }.copied().unwrap_or_default();
        let settings = if d.initial.valid() { d.initial } else { Settings::default() };
        let keys: Vec<_> = bindings.move_keys.iter().chain(&bindings.action_keys).flatten().copied().map(u32::from).collect();
        let buttons = bindings.action_pad.iter().fold(0, |all, b| all | b);
        let free = |code: u32| (!keys.contains(&code)).then_some(code);
        let quit_label = copy(d.quit_label, 64, "");
        let toast_text = copy(d.notice, 200, "");
        Box::into_raw(Box::new(Overlay {
            host: d.host,
            events: Vec::new(),
            ini: copy(d.ini_path, 1024, ""),
            cfg: copy(d.cfg_path, 1024, ""),
            platform: copy(d.platform, 64, "?"),
            build: copy(d.build, 64, "?"),
            quit_label: if quit_label.is_empty() { b"Quit to launcher".into() } else { quit_label },
            session_note: copy(d.session_note, 160, ""),
            renderer: Vec::new(),
            upscalers_available: d.upscalers_available != 0,
            boot: settings,
            saved: settings,
            edit: settings,
            bindings,
            menu_key: free(key::F1),
            fps_key: free(key::F2),
            cards_key: free(key::F3),
            start_bound: buttons & pad::START != 0,
            back_bound: buttons & pad::BACK != 0,
            trigger_bound: buttons & pad::LEFT_TRIGGER != 0,
            open: false,
            cards: None,
            tab: 0,
            row: 0,
            menu_scroll: 0,
            button: APPLY,
            items: Vec::new(),
            status: "",
            status_until: 0,
            now: 0,
            repeat: Repeat::default(),
            quit_armed: false,
            return_armed: false,
            external: false,
            no_layers: false,
            pad_input: false,
            pointer_mode: false,
            #[cfg(fgo_ps5)]
            finger: None,
            #[cfg(fgo_ps5)]
            clicked: false,
            #[cfg(fgo_ps5)]
            shown: 0.0,
            #[cfg(fgo_ps5)]
            landed: [0.0; 2],
            focus: Focus::default(),
            ways: Repeat::default(),
            ring_of: [0; 2],
            frame: Picture::default(),
            touch_down: false,
            real_down: false,
            touch: [0.5; 2],
            pad_ns: 0,
            reload: Reload::No,
            by_pad: None,
            pad_there: false,
            hints: Hints::default(),
            pad_before: 0,
            suppress: 0,
            ring: VecDeque::with_capacity(RING + 1),
            rates_from: None,
            rates: [0.0; 3],
            text_due: true,
            counter_mode: 0,
            average: 0.0,
            percentiles: [0.0; 3],
            work_p50: 0.0,
            gpu_ms: -1.0,
            lines: Vec::new(),
            presents_seen: 0,
            stats: Stats::default(),
            target: None,
            view: [0; 2],
            k: 0.0,
            font: Font::default(),
            menu: Picture::default(),
            menu_dirty: false,
            counter: Picture::default(),
            counter_drawn: Vec::new(),
            cursor: Picture::default(),
            cursor_pressed: None,
            toast: Picture::default(),
            toast_drawn: false,
            toast_until: if toast_text.is_empty() { 0 } else { u64::MAX },
            toast_text,
            counters: Counters::default(),
        }))
    }
    /// # Safety
    /// See `fgo_overlay_create`; `o` is not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_destroy(o: *mut Overlay) {
        if !o.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(o) });
        }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_settings(o: *const Overlay) -> *const Settings {
        // SAFETY: the caller's promise; the address alone is taken.
        if o.is_null() { null() } else { unsafe { &raw const (*o).edit } }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_menu_open(o: *const Overlay) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { o.as_ref() }.is_some_and(|o| o.open || o.cards.is_some()).into()
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_menu_external(o: *const Overlay) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { o.as_ref() }.is_some_and(|o| o.external && o.cards.is_none()).into()
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_advanced_telemetry(o: *const Overlay) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { o.as_ref() }.is_some_and(Overlay::advanced).into()
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_open_menu(o: *mut Overlay) {
        // SAFETY: the caller's promise.
        unsafe { with(o, Overlay::open_menu) };
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_close_menu(o: *mut Overlay) {
        let close = |o: &mut Overlay| {
            if o.open {
                o.close(false);
            }
        };
        // SAFETY: the caller's promise.
        unsafe { with(o, close) };
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_get_counters(o: *const Overlay, out: *mut Counters) {
        // SAFETY: the caller's promise.
        if let (Some(o), false) = (unsafe { o.as_ref() }, out.is_null()) {
            // SAFETY: the same.
            unsafe { out.write(o.counters) };
        }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_key(o: *mut Overlay, e: *const HostEvent) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { e.as_ref().is_some_and(|e| with(o, |o| o.key(e.kind, e.code))).into() }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_pointer(o: *mut Overlay, e: *const Pointer) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { e.as_ref().is_some_and(|e| with(o, |o| o.pointer(*e))).into() }
    }
    /// # Safety
    /// See `fgo_overlay_create`. `to_game` may be `pad`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_pad(o: *mut Overlay, now_ns: u64, pad: *const Pad, to_game: *mut Pad) {
        if to_game.is_null() {
            return;
        }
        // SAFETY: the caller's promise.
        unsafe {
            let pad = pad.as_ref().copied().filter(|p| p.connected != 0).unwrap_or_default();
            to_game.write(pad);
            if !o.is_null() {
                let game = with(o, |o| o.pad(now_ns, &pad));
                to_game.write(game.unwrap_or(Pad { connected: pad.connected, ..Pad::default() }));
            }
        }
    }
    /// # Safety
    /// See `fgo_overlay_create`. The layers' pixels live until the next call.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_present(o: *mut Overlay, s: *const Stats, t: *const Target, out: *mut Frame) {
        // SAFETY: the caller's promise; the frame's layers are written one by one, never read.
        unsafe {
            if out.is_null() {
                return;
            }
            let layers = s.as_ref().map(|s| with(o, |o| o.present(s, t.as_ref()))).unwrap_or_default();
            (&raw mut (*out).count).write(layers.len() as u32);
            for (i, layer) in layers.into_iter().enumerate() {
                (&raw mut (*out).layer[i]).write(layer);
            }
        }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_get_menu_view(o: *const Overlay, v: *mut View) {
        if !v.is_null() {
            // SAFETY: the caller's promise.
            unsafe { v.write(o.as_ref().map_or(View::CLOSED, View::of)) };
        }
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_menu_action(o: *mut Overlay, action: c_int, index: c_int, dir: c_int) {
        // SAFETY: the caller's promise.
        unsafe { with(o, |o| o.action(action, index, dir)) };
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_set_menu_external(o: *mut Overlay, on: c_int) {
        // SAFETY: the caller's promise.
        unsafe { with(o, |o| (o.external, o.menu_dirty) = (on != 0, true)) };
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_set_layers_available(o: *mut Overlay, available: c_int) {
        // SAFETY: the caller's promise.
        unsafe { with(o, |o| o.no_layers = available == 0) };
    }
    /// # Safety
    /// See `fgo_overlay_create`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_set_renderer(o: *mut Overlay, name: *const c_char) {
        // SAFETY: the caller's promise.
        unsafe { with(o, |o| o.renderer = cut(bytes(name).unwrap_or_default().to_vec(), 64)) };
    }
    /// # Safety
    /// See `fgo_overlay_create`; `out` is writable for `room` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_overlay_describe(o: *const Overlay, out: *mut u8, room: usize) {
        if !out.is_null() {
            // SAFETY: the caller's promise.
            unsafe { put_text(slice::from_raw_parts_mut(out, room), &o.as_ref().map(Overlay::describe).unwrap_or_default()) };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ptr::null;

    fn make_overlay(initial: Settings) -> Box<Overlay> {
        let desc = ffi::Desc {
            ini_path: null(),
            cfg_path: null(),
            platform: null(),
            build: null(),
            notice: null(),
            quit_label: null(),
            session_note: null(),
            bindings: null(),
            upscalers_available: 1,
            initial,
            host: ffi::Host {
                user: std::ptr::null_mut(),
                apply: None,
                touch: None,
                release_game_input: None,
                quit: None,
                can_return_to_menu: None,
                return_to_menu: None,
                ui_event: None,
            },
        };
        // SAFETY: valid descriptor pointing to nothing external; Box takes ownership back immediately.
        unsafe { Box::from_raw(ffi::fgo_overlay_create(&desc)) }
    }

    #[test]
    fn menu_scrolls_to_bottom_row_and_clicks_scrolled_row() {
        let mut s = Settings::default();
        s[Key::RenderScale] = 5;
        s[Key::Upscaler] = FSR2;
        s[Key::UiScale] = 150;
        let mut o = make_overlay(s);
        let stats = Stats { now_ns: 1_000_000_000, render: [1280, 720], ..Stats::default() };
        o.open_menu();
        let _ = o.present(&stats, None);
        let l = o.layout();
        let vis = o.visible_rows(&l);
        assert!(o.items.len() > vis, "expected Graphics to overflow at UiScale=150%: items={} vis={vis}", o.items.len());
        assert_eq!(o.menu_scroll, 0);

        /* scroll down to the very last item row (Motion blur) */
        let last = o.items.len() - 1;
        while o.row < last {
            o.move_row(1);
            assert!(o.row >= o.menu_scroll && o.row < o.menu_scroll + vis);
        }
        assert_eq!(o.row, last);
        assert_eq!(o.menu_scroll, o.items.len() - vis);
        assert_eq!(&*o.items[o.row].label, b"Motion blur");
        let _ = o.present(&stats, None);

        /* clicking the last visible slot hits the scrolled row (Motion blur) */
        let before = o.edit[Key::MotionBlur];
        let slot = last - o.menu_scroll;
        let px_x = l.x + l.pad + 10;
        let px_y = l.y + l.rows_y + slot as i32 * l.row_h + l.row_h / 2;
        let part = |n: i32, of: u32| ((n as f32 + 0.5) / of as f32 * 65535.0) as u16;
        assert!(o.pointer(Pointer { kind: POINTER_DOWN, x: part(px_x, stats.render[0]), y: part(px_y, stats.render[1]) }));
        assert_eq!(o.row, last);
        assert_ne!(o.edit[Key::MotionBlur], before);

        /* switching to a tab where all rows fit resets menu_scroll to 0 */
        o.turn_to(1);
        assert!(o.items.len() <= o.visible_rows(&o.layout()));
        assert_eq!(o.menu_scroll, 0);

        /* closing and reopening menu resets menu_scroll to 0 */
        o.turn_to(0);
        while o.row < last {
            o.move_row(1);
        }
        assert!(o.menu_scroll > 0);
        o.close(false);
        o.open_menu();
        assert_eq!(o.menu_scroll, 0);
    }

    #[test]
    fn menu_scroll_stays_zero_when_all_rows_fit() {
        let mut s = Settings::default();
        s[Key::UiScale] = 100;
        let mut o = make_overlay(s);
        let stats = Stats { now_ns: 1_000_000_000, render: [1280, 720], ..Stats::default() };
        o.open_menu();
        let _ = o.present(&stats, None);
        assert!(o.items.len() <= o.visible_rows(&o.layout()));
        for _ in 0..o.items.len() + 2 {
            assert_eq!(o.menu_scroll, 0);
            o.move_row(1);
        }
        assert_eq!(o.menu_scroll, 0);
    }
}
