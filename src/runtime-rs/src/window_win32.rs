//! The game's window on Windows: its messages as keys, focus, text and pointer events, and its place on the monitor
//! (contract: `experiments/renderer-001/window_win32.h`).
//!
//! Windows calls the window's procedure again from inside some of the calls made here (`SetCapture`, `SetWindowPos`,
//! `DestroyWindow`), and a sink may replace itself: the state is cells, never borrowed across a call.
use crate::{
    Status,
    presentation::{self, InputEvent, InputSink, PointerEvent, PointerSink, host, mouse, pointer},
};
use std::{
    cell::Cell,
    ffi::{c_char, c_void},
    ptr::null_mut,
};
use win32::*;

/// `fgo_window`.
#[repr(C)]
pub struct Window {
    window: Cell<Hwnd>,
    dc: Cell<*mut c_void>,
    pointer_sink: Cell<PointerSink>,
    pointer_user: Cell<*mut c_void>,
    pointer_down: Cell<u32>,
    pointer_x: Cell<u16>,
    pointer_y: Cell<u16>,
    input_sink: Cell<InputSink>,
    input_user: Cell<*mut c_void>,
    /// Which of the other buttons are down, and whether the mouse was captured for them.
    aux_buttons: Cell<u32>,
    aux_capture: Cell<u32>,
    /// The first byte of a double-byte character, until the second one comes.
    text_lead: Cell<u32>,
    /// The player closed the window: it is hidden, and lives until the owner's teardown.
    close_requested: Cell<u32>,
    /// The picture's size when its shape is kept, else 0 x 0.
    content_w: Cell<u32>,
    content_h: Cell<u32>,
}
const _: () = assert!(size_of::<Window>() == 80);

/// Physical keys (`FGO_KEY_*`) of scan code set 1, by scan code.
#[rustfmt::skip]
const PLAIN: [u8; 0x59] = [
    0x00, 0x29, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, 0x2e, 0x2a, 0x2b, // Esc 1..0 - = Backspace Tab
    0x14, 0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, 0x30, 0x28, 0xe0, 0x04, 0x16, // QWERTYUIOP [ ] Enter Ctrl A S
    0x07, 0x09, 0x0a, 0x0b, 0x0d, 0x0e, 0x0f, 0x33, 0x34, 0x35, 0xe1, 0x31, 0x1d, 0x1b, 0x06, 0x19, // DFGHJKL ; ' ` Shift \ ZXCV
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xe5, 0x55, 0xe2, 0x2c, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, // BNM , . / Shift KP* Alt Space Caps F1..F5
    0x3f, 0x40, 0x41, 0x42, 0x43, 0x00, 0x47, 0x5f, 0x60, 0x61, 0x56, 0x5c, 0x5d, 0x5e, 0x57, 0x59, // F6..F10 - Scroll KP 7 8 9 - 4 5 6 + 1
    0x5a, 0x5b, 0x62, 0x63, 0x00, 0x00, 0x64, 0x44, 0x45,                                           // KP 2 3 0 . - - < F11 F12
];
/// The key of a message's scan code (bits 16 to 23) and extended bit (24); 0 for none.
fn key_code(position: isize) -> u32 {
    let scan = (position >> 16) as usize & 0xff;
    if position >> 24 & 1 == 0 {
        return PLAIN.get(scan).copied().unwrap_or(0).into();
    }
    match scan {
        0x1c => 0x58, // keypad Enter
        0x1d => 0xe4, // right Ctrl
        0x35 => 0x54, // keypad /
        0x38 => 0xe6, // right Alt
        0x47 => 0x4a, // Home
        0x48 => 0x52, // Up
        0x49 => 0x4b, // Page Up
        0x4b => 0x50, // Left
        0x4d => 0x4f, // Right
        0x4f => 0x4d, // End
        0x50 => 0x51, // Down
        0x51 => 0x4e, // Page Down
        0x52 => 0x49, // Insert
        0x53 => 0x4c, // Delete
        0x5b => 0xe3, // left Windows
        0x5c => 0xe7, // right Windows
        _ => 0,
    }
}
/// A client coordinate over the whole client as 0..=65535.
fn along(at: i32, side: i32) -> u16 {
    match side - 1 {
        last if last <= 0 || at <= 0 => 0,
        last if at >= last => u16::MAX,
        last => (i64::from(at) * i64::from(u16::MAX) / i64::from(last)) as u16,
    }
}
fn low(v: isize) -> i32 {
    (v as u16 as i16).into()
}
fn high(v: isize) -> i32 {
    ((v >> 16) as u16 as i16).into()
}

impl Window {
    fn empty() -> Self {
        Self {
            window: Cell::new(null_mut()),
            dc: Cell::new(null_mut()),
            pointer_sink: Cell::new(None),
            pointer_user: Cell::new(null_mut()),
            pointer_down: Cell::new(0),
            pointer_x: Cell::new(0),
            pointer_y: Cell::new(0),
            input_sink: Cell::new(None),
            input_user: Cell::new(null_mut()),
            aux_buttons: Cell::new(0),
            aux_capture: Cell::new(0),
            text_lead: Cell::new(0),
            close_requested: Cell::new(0),
            content_w: Cell::new(0),
            content_h: Cell::new(0),
        }
    }
    fn exists(&self) -> bool {
        IsWindow(self.window.get()) != 0
    }
    /// Windows gives a window's focus and capture to its own thread only.
    fn ours(&self) -> bool {
        self.exists() && GetWindowThreadProcessId(self.window.get(), None) == GetCurrentThreadId()
    }
    fn captured(&self) -> bool {
        GetCapture() == self.window.get()
    }

    /* events */
    fn point(&self, kind: u32) {
        let event = PointerEvent { kind, x: self.pointer_x.get(), y: self.pointer_y.get() };
        if let Some(sink) = self.pointer_sink.get() {
            // SAFETY: the sink came with its user, and is replaced on this thread only.
            unsafe { sink(self.pointer_user.get(), &event) }
        }
    }
    fn input(&self, kind: u32, code: u32) {
        if let Some(sink) = self.input_sink.get() {
            // SAFETY: as above.
            unsafe { sink(self.input_user.get(), &InputEvent { kind, code }) }
        }
    }
    /// Takes the pointer's position, beyond the client too while it is held. False: not on the picture.
    fn locate(&self, position: isize) -> bool {
        let mut client = Rect::default();
        if GetClientRect(self.window.get(), &mut client) == 0 || client.right <= client.left || client.bottom <= client.top {
            return false;
        }
        let (x, y, content) = (low(position), high(position), [self.content_w.get(), self.content_h.get()]);
        let found = if content[0] != 0 && content[1] != 0 {
            let place = presentation::fit(content, client.size().map(|n| n as u32));
            place.pointer(x.into(), y.into(), self.pointer_down.get() != 0)
        } else {
            Some((along(x, client.right), along(y, client.bottom)))
        };
        if let Some((x, y)) = found {
            self.pointer_x.set(x);
            self.pointer_y.set(y);
        }
        found.is_some()
    }
    fn pointer_reset(&self) {
        if self.pointer_down.replace(0) == 0 {
            return;
        }
        if self.captured() && self.aux_buttons.get() == 0 {
            ReleaseCapture();
        }
        self.point(pointer::RESET);
    }
    fn button(&self, code: u32, down: bool) {
        let (bit, held) = (1 << (code - mouse::RIGHT), self.aux_buttons.get());
        if down == (held & bit != 0) {
            return;
        }
        if down {
            /* so that the release is seen outside of the client too */
            if held == 0 && !self.captured() {
                SetCapture(self.window.get());
                self.aux_capture.set(1);
            }
            self.aux_buttons.set(self.aux_buttons.get() | bit);
            self.input(host::KEY_DOWN, code);
        } else {
            self.aux_buttons.set(held & !bit);
            self.input(host::KEY_UP, code);
            if self.aux_buttons.get() == 0 {
                self.release_aux();
            }
        }
    }
    /// The mouse, if it was captured for these buttons and the pointer does not hold it.
    fn release_aux(&self) {
        if self.aux_capture.replace(0) != 0 && self.pointer_down.get() == 0 && self.captured() {
            ReleaseCapture();
        }
    }
    /// Another window has the mouse: the releases will not come here.
    fn buttons_lost(&self) {
        for code in mouse::RIGHT..=mouse::X2 {
            let (bit, held) = (1 << (code - mouse::RIGHT), self.aux_buttons.get());
            if held & bit != 0 {
                self.aux_buttons.set(held & !bit);
                self.input(host::KEY_UP, code);
            }
        }
        self.aux_capture.set(0);
    }
    /// A typed character of the active code page, of one or two messages.
    fn text(&self, byte: u8) {
        let lead = self.text_lead.replace(0);
        if lead == 0 && IsDBCSLeadByte(byte) != 0 {
            return self.text_lead.set(byte.into());
        }
        let (bytes, mut wide) = ([lead as u8, byte], [0u16; 2]);
        let bytes = if lead == 0 { &bytes[1..] } else { &bytes[..] };
        // SAFETY: both arrays with their lengths.
        let n = unsafe { MultiByteToWideChar(0, 0, bytes.as_ptr(), bytes.len() as i32, wide.as_mut_ptr(), 2) };
        if n < 1 {
            return;
        }
        let pair = if n == 2 { char::decode_utf16(wide).next().and_then(Result::ok).filter(|c| c.len_utf16() == 2) } else { None };
        let c = pair.map_or(wide[0].into(), u32::from);
        if c >= 0x20 && c != 0x7f {
            self.input(host::TEXT, c);
        }
    }
    /// The answer to a message for the input sink; None: also the pointer's, or Windows' own.
    fn input_message(&self, message: u32, a: usize, b: isize) -> Option<isize> {
        let side = if a >> 16 & 0xffff == 1 { mouse::X1 } else { mouse::X2 };
        match message {
            WM_KEYDOWN | WM_SYSKEYDOWN => {
                /* bit 30: it was already down, the keyboard repeats it */
                let code = key_code(b);
                if code != 0 && b & 1 << 30 == 0 {
                    self.input(host::KEY_DOWN, code);
                }
                /* the system's keep their use (Alt+F4, the window's menu) */
                return (message == WM_KEYDOWN).then_some(0);
            }
            WM_KEYUP | WM_SYSKEYUP => {
                let code = key_code(b);
                if code != 0 {
                    self.input(host::KEY_UP, code);
                }
                return (message == WM_KEYUP).then_some(0);
            }
            WM_CHAR => self.text(a as u8),
            WM_RBUTTONDOWN | WM_RBUTTONUP => self.button(mouse::RIGHT, message == WM_RBUTTONDOWN),
            WM_MBUTTONDOWN | WM_MBUTTONUP => self.button(mouse::MIDDLE, message == WM_MBUTTONDOWN),
            WM_XBUTTONDOWN | WM_XBUTTONUP => {
                self.button(side, message == WM_XBUTTONDOWN);
                return Some(1);
            }
            WM_CAPTURECHANGED => {
                if b != self.window.get() as isize {
                    self.buttons_lost();
                }
                return None;
            }
            WM_SETFOCUS => {
                self.input(host::FOCUS_GAINED, 0);
                return None;
            }
            WM_KILLFOCUS => {
                self.aux_buttons.set(0);
                self.release_aux();
                self.input(host::FOCUS_LOST, 0);
                return None;
            }
            _ => return None,
        }
        Some(0)
    }
    /// The same for the pointer.
    fn pointer_message(&self, message: u32, b: isize) -> Option<isize> {
        let held = self.pointer_down.get() != 0;
        match message {
            WM_LBUTTONDOWN if !held && self.locate(b) => {
                self.pointer_down.set(1);
                SetCapture(self.window.get());
                if self.captured() {
                    self.point(pointer::DOWN);
                } else {
                    self.pointer_down.set(0);
                }
            }
            WM_MOUSEMOVE if held && self.locate(b) => self.point(pointer::MOVE),
            WM_LBUTTONUP if held && !self.locate(b) => self.pointer_reset(),
            WM_LBUTTONUP if held => {
                self.pointer_down.set(0);
                if self.captured() && self.aux_buttons.get() == 0 {
                    ReleaseCapture();
                }
                self.point(pointer::UP);
            }
            WM_LBUTTONDOWN | WM_MOUSEMOVE | WM_LBUTTONUP => {}
            WM_KILLFOCUS | WM_CAPTURECHANGED | WM_CANCELMODE => {
                self.pointer_reset();
                return None;
            }
            _ => return None,
        }
        Some(0)
    }
    fn message(&self, message: u32, a: usize, b: isize) -> Option<isize> {
        if message == WM_CLOSE {
            self.close_requested.set(1);
            if presentation::hides_when_closed() {
                ShowWindow(self.window.get(), SW_HIDE);
            }
            return Some(0);
        }
        let input = self.input_sink.get().and_then(|_| self.input_message(message, a, b));
        input.or_else(|| self.pointer_sink.get().and_then(|_| self.pointer_message(message, b)))
    }

    /* its life */
    fn detach(&self) {
        self.pointer_sink.set(None);
        self.pointer_user.set(null_mut());
        self.pointer_down.set(0);
        self.input_sink.set(None);
        self.input_user.set(null_mut());
        self.aux_buttons.set(0);
        self.aux_capture.set(0);
    }
    fn create(&self, size: [u32; 2], title: *const c_char) -> bool {
        let class = WndClass {
            style: CS_OWNDC,
            procedure: Some(procedure),
            class_extra: 0,
            window_extra: 0,
            instance: GetModuleHandleA(None),
            icon: null_mut(),
            cursor: null_mut(),
            /* dark until the first picture, which takes seconds on a cold start */
            background: CreateSolidBrush(6 | 10 << 8 | 20 << 16),
            menu: null_mut(),
            name: CLASS.as_ptr(),
        };
        if RegisterClassA(&class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS {
            return false;
        }
        let [width, height] = framed(size.map(|n| n as i32));
        let default = CW_USEDEFAULT;
        // SAFETY: the class above; the title is the caller's, and so is this structure, which outlives the window.
        let window = unsafe {
            let user = (&raw const *self).cast_mut().cast();
            CreateWindowExA(0, CLASS.as_ptr(), title, WS_OVERLAPPEDWINDOW, default, default, width, height, null_mut(), null_mut(), class.instance, user)
        };
        self.window.set(window);
        if window.is_null() {
            return false;
        }
        self.dc.set(GetDC(window));
        if self.dc.get().is_null() {
            DestroyWindow(window);
            self.window.set(null_mut());
            return false;
        }
        ShowWindow(window, SW_SHOWNOACTIVATE);
        pump();
        true
    }
    fn destroy(&self) {
        if self.exists() {
            self.set_pointer_sink(None, null_mut());
            self.set_input_sink(None, null_mut());
        }
        if !self.dc.get().is_null() {
            ReleaseDC(self.window.get(), self.dc.get());
        }
        if !self.window.get().is_null() {
            DestroyWindow(self.window.get());
        }
        self.window.set(null_mut());
        self.dc.set(null_mut());
        self.detach();
        self.pointer_x.set(0);
        self.pointer_y.set(0);
    }
    /// Whether this only takes a sink from a window that is gone, which is no error: the runtime's end does it.
    fn already_gone(&self, attaches: bool) -> bool {
        let gone = !attaches && !self.exists();
        if gone {
            self.detach();
        }
        gone
    }
    fn set_pointer_sink(&self, sink: PointerSink, user: *mut c_void) -> Status {
        if self.already_gone(sink.is_some()) {
            return Status::Ok;
        }
        if !self.ours() {
            return Status::Invalid;
        }
        /* first without any: releasing the mouse calls the procedure, which must find neither the old nor the new one */
        self.pointer_sink.set(None);
        self.pointer_user.set(null_mut());
        self.pointer_down.set(0);
        self.pointer_x.set(0);
        self.pointer_y.set(0);
        if self.captured() {
            ReleaseCapture();
        }
        self.pointer_user.set(if sink.is_some() { user } else { null_mut() });
        self.pointer_sink.set(sink);
        Status::Ok
    }
    fn set_input_sink(&self, sink: InputSink, user: *mut c_void) -> Status {
        if self.already_gone(sink.is_some()) {
            return Status::Ok;
        }
        if !self.ours() {
            return Status::Invalid;
        }
        self.input_sink.set(None);
        self.input_user.set(null_mut());
        self.aux_buttons.set(0);
        self.release_aux();
        self.input_user.set(if sink.is_some() { user } else { null_mut() });
        self.input_sink.set(sink);
        let focused = GetFocus() == self.window.get();
        self.input(if focused { host::FOCUS_GAINED } else { host::FOCUS_LOST }, 0);
        Status::Ok
    }
    /// Queues the message the keyboard or the mouse would have sent.
    fn post_key(&self, code: u32, down: bool) -> Status {
        let (message, a, b) = match code {
            mouse::RIGHT..=mouse::X2 => {
                let (press, release, which) = match code {
                    mouse::RIGHT => (WM_RBUTTONDOWN, WM_RBUTTONUP, 0),
                    mouse::MIDDLE => (WM_MBUTTONDOWN, WM_MBUTTONUP, 0),
                    _ => (WM_XBUTTONDOWN, WM_XBUTTONUP, code as usize - mouse::X1 as usize + 1),
                };
                let at = u32::from(self.pointer_x.get()) | u32::from(self.pointer_y.get()) << 16;
                (if down { press } else { release }, which << 16, at as i32 as isize)
            }
            0 => return Status::Invalid,
            _ => {
                let mut positions = (0..2).flat_map(|extended| (1..0x80).map(move |scan| 1 | scan << 16 | extended << 24));
                let Some(position) = positions.find(|&p| key_code(p) == code) else {
                    return Status::Invalid;
                };
                let scan = (position >> 16 & 0xff) as u32 | if position >> 24 & 1 != 0 { 0xe000 } else { 0 };
                /* it was down, it goes up */
                let up = if down { 0 } else { 0xc000_0000 };
                (if down { WM_KEYDOWN } else { WM_KEYUP }, MapVirtualKeyA(scan, MAPVK_VSC_TO_VK_EX) as usize, position | up)
            }
        };
        if !self.exists() {
            return Status::Invalid;
        }
        // SAFETY: these messages carry numbers only.
        if unsafe { PostMessageA(self.window.get(), message, a, b) } != 0 { Status::Ok } else { Status::Unavailable }
    }

    /* its place */
    fn monitor(&self) -> Option<MonitorInfo> {
        let mut info = MonitorInfo { size: size_of::<MonitorInfo>() as u32, ..Default::default() };
        let found = self.exists() && GetMonitorInfoA(MonitorFromWindow(self.window.get(), MONITOR_DEFAULTTOPRIMARY), &mut info) != 0;
        found.then_some(info)
    }
    /// In the middle of `area`.
    fn place(&self, style: u32, area: Rect, [width, height]: [i32; 2]) {
        let [across, down] = area.size();
        // SAFETY: a style is a number; the window's pointer (`GWLP_USERDATA`) is not touched.
        unsafe { SetWindowLongPtrA(self.window.get(), GWL_STYLE, (style | WS_VISIBLE) as isize) };
        let (x, y) = (area.left + (across - width) / 2, area.top + (down - height) / 2);
        SetWindowPos(self.window.get(), null_mut(), x, y, width, height, SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    /// The client's size stays: framed in the work area when that fits, else without a frame (2).
    fn place_interactive(&self) -> i32 {
        let mut client = Rect::default();
        if !self.exists() || GetClientRect(self.window.get(), &mut client) == 0 {
            return 0;
        }
        let Some(monitor) = self.monitor() else { return 0 };
        let outer = framed(client.size());
        if holds(monitor.work, outer) {
            self.place(WS_OVERLAPPEDWINDOW, monitor.work, outer);
            return 1;
        }
        self.place(WS_POPUP, monitor.whole, client.size());
        2
    }
    /// Framed: the picture's size, or the largest of its shape that fits.
    fn place_framed(&self, size: [u32; 2]) -> bool {
        let Some(monitor) = self.monitor().filter(|_| size[0] != 0 && size[1] != 0) else { return false };
        let (border, work) = (framed([0, 0]), monitor.work.size());
        let room = [work[0] - border[0], work[1] - border[1]];
        if room[0] <= 0 || room[1] <= 0 {
            return false;
        }
        let mut client = size.map(|n| n as i32);
        if client[0] > room[0] || client[1] > room[1] {
            let scale = (f64::from(room[0]) / f64::from(client[0])).min(f64::from(room[1]) / f64::from(client[1]));
            client = client.map(|n| (f64::from(n) * scale) as i32);
        }
        self.place(WS_OVERLAPPEDWINDOW, monitor.work, [client[0] + border[0], client[1] + border[1]]);
        true
    }
    /// Without a frame over the whole monitor.
    fn fill_monitor(&self) -> bool {
        let monitor = self.monitor();
        if let Some(m) = &monitor {
            self.place(WS_POPUP, m.whole, m.whole.size());
        }
        monitor.is_some()
    }
    fn place_scaled(&self, size: [u32; 2], fill: bool) -> bool {
        let Some(monitor) = self.monitor() else { return false };
        let outer = framed(size.map(|n| n as i32));
        if fill || !holds(monitor.work, outer) {
            return self.fill_monitor();
        }
        self.place(WS_OVERLAPPEDWINDOW, monitor.work, outer);
        true
    }
    fn activate(&self) -> Status {
        if !self.ours() {
            return Status::Invalid;
        }
        self.place_interactive();
        let window = self.window.get();
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        SetFocus(window);
        if GetFocus() == window { Status::Ok } else { Status::Unavailable }
    }
}
/// The size of a framed window with this client.
fn framed([width, height]: [i32; 2]) -> [i32; 2] {
    let mut rect = Rect { left: 0, top: 0, right: width, bottom: height };
    AdjustWindowRect(&mut rect, WS_OVERLAPPEDWINDOW, 0);
    rect.size()
}
fn holds(area: Rect, [width, height]: [i32; 2]) -> bool {
    let [across, down] = area.size();
    width <= across && height <= down
}
/// Gives every waiting message of this thread to its window.
fn pump() {
    let mut message = Message::default();
    while PeekMessageA(&mut message, null_mut(), 0, 0, PM_REMOVE) != 0 {
        TranslateMessage(&message);
        // SAFETY: as Windows gave it.
        unsafe { DispatchMessageA(&message) };
    }
}
/// # Safety
/// Called by Windows for a window of `Window::create`.
unsafe extern "system" fn procedure(w: Hwnd, message: u32, a: usize, b: isize) -> isize {
    // SAFETY: the window's own pointer is the one of `create`, whose structure lives longer; it is removed with the
    // window. The structures behind `b` are those of their messages.
    unsafe {
        if message == WM_NCCREATE {
            let made = *(b as *const *const Window); /* the first field of CREATESTRUCTA */
            if let Some(window) = made.as_ref() {
                window.window.set(w);
                SetWindowLongPtrA(w, GWLP_USERDATA, made as isize);
            }
        }
        if let Some(window) = (GetWindowLongPtrA(w, GWLP_USERDATA) as *const Window).as_ref() {
            if message == WM_NCDESTROY {
                window.detach();
                SetWindowLongPtrA(w, GWLP_USERDATA, 0);
            }
            if let Some(answer) = window.message(message, a, b) {
                return answer;
            }
        }
        let answer = DefWindowProcA(w, message, a, b);
        if message == WM_GETMINMAXINFO {
            /* a client of the desktop's size is larger with its frame: up to 4096 pixels and a frame are allowed */
            let largest = &mut (*(b as *mut [Point; 5]))[4];
            largest.x = largest.x.max(4224);
            largest.y = largest.y.max(4224);
        }
        answer
    }
}

/// The pixels of the primary display, whatever its scaling in Windows is.
pub fn primary_display() -> Option<[u32; 2]> {
    let mut mode = DeviceMode { before: [0; 18], size: size_of::<DeviceMode>() as u16, extra: 0, between: [0; 17], picture: [0; 2], flags: 0, frequency: 0, after: [0; 8] };
    // SAFETY: no name is the primary display; the structure says its size.
    (unsafe { EnumDisplaySettingsA(std::ptr::null(), ENUM_CURRENT_SETTINGS, &mut mode) } != 0).then_some(mode.picture)
}

/// The part of Windows used here. What takes only a handle or a reference is safe: Windows checks handles.
mod win32 {
    use std::ffi::{CStr, c_char, c_void};
    pub type Hwnd = *mut c_void;
    pub const CLASS: &CStr = c"FGOOwnedRenderer001";
    pub const CS_OWNDC: u32 = 0x20;
    pub const CW_USEDEFAULT: i32 = i32::MIN;
    pub const ERROR_CLASS_ALREADY_EXISTS: u32 = 1410;
    pub const ENUM_CURRENT_SETTINGS: u32 = u32::MAX;
    pub const GWL_STYLE: i32 = -16;
    pub const GWLP_USERDATA: i32 = -21;
    pub const MAPVK_VSC_TO_VK_EX: u32 = 3;
    pub const MONITOR_DEFAULTTOPRIMARY: u32 = 1;
    pub const PM_REMOVE: u32 = 1;
    pub const SW_HIDE: i32 = 0;
    pub const SW_SHOWNOACTIVATE: i32 = 4;
    pub const SW_SHOW: i32 = 5;
    pub const SWP_NOZORDER: u32 = 0x4;
    pub const SWP_FRAMECHANGED: u32 = 0x20;
    pub const WS_OVERLAPPEDWINDOW: u32 = 0x00cf_0000;
    pub const WS_POPUP: u32 = 0x8000_0000;
    pub const WS_VISIBLE: u32 = 0x1000_0000;
    pub const WM_SETFOCUS: u32 = 0x07;
    pub const WM_KILLFOCUS: u32 = 0x08;
    pub const WM_CLOSE: u32 = 0x10;
    pub const WM_CANCELMODE: u32 = 0x1f;
    pub const WM_GETMINMAXINFO: u32 = 0x24;
    pub const WM_NCCREATE: u32 = 0x81;
    pub const WM_NCDESTROY: u32 = 0x82;
    pub const WM_KEYDOWN: u32 = 0x100;
    pub const WM_KEYUP: u32 = 0x101;
    pub const WM_CHAR: u32 = 0x102;
    pub const WM_SYSKEYDOWN: u32 = 0x104;
    pub const WM_SYSKEYUP: u32 = 0x105;
    pub const WM_MOUSEMOVE: u32 = 0x200;
    pub const WM_LBUTTONDOWN: u32 = 0x201;
    pub const WM_LBUTTONUP: u32 = 0x202;
    pub const WM_RBUTTONDOWN: u32 = 0x204;
    pub const WM_RBUTTONUP: u32 = 0x205;
    pub const WM_MBUTTONDOWN: u32 = 0x207;
    pub const WM_MBUTTONUP: u32 = 0x208;
    pub const WM_XBUTTONDOWN: u32 = 0x20b;
    pub const WM_XBUTTONUP: u32 = 0x20c;
    pub const WM_CAPTURECHANGED: u32 = 0x215;

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    pub struct Point {
        pub x: i32,
        pub y: i32,
    }
    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    pub struct Rect {
        pub left: i32,
        pub top: i32,
        pub right: i32,
        pub bottom: i32,
    }
    impl Rect {
        pub fn size(self) -> [i32; 2] {
            [self.right - self.left, self.bottom - self.top]
        }
    }
    /// `MONITORINFOEXA`.
    #[repr(C)]
    #[derive(Default)]
    pub struct MonitorInfo {
        pub size: u32,
        pub whole: Rect,
        pub work: Rect,
        pub flags: u32,
        pub device: [u8; 32],
    }
    /// `DEVMODEA`: only the picture's size and the refresh rate are read.
    #[repr(C)]
    pub struct DeviceMode {
        pub before: [u16; 18],
        pub size: u16,
        pub extra: u16,
        pub between: [u32; 17],
        pub picture: [u32; 2],
        pub flags: u32,
        pub frequency: u32,
        pub after: [u32; 8],
    }
    const _: () = assert!(size_of::<MonitorInfo>() == 72 && size_of::<DeviceMode>() == 156 && std::mem::offset_of!(DeviceMode, picture) == 108 && std::mem::offset_of!(DeviceMode, frequency) == 120);
    /// `MSG`.
    #[repr(C)]
    pub struct Message {
        window: Hwnd,
        message: u32,
        a: usize,
        b: isize,
        time: u32,
        at: Point,
        private: u32,
    }
    impl Default for Message {
        fn default() -> Self {
            Self { window: std::ptr::null_mut(), message: 0, a: 0, b: 0, time: 0, at: Point::default(), private: 0 }
        }
    }
    pub type Procedure = unsafe extern "system" fn(Hwnd, u32, usize, isize) -> isize;
    /// `WNDCLASSA`.
    #[repr(C)]
    pub struct WndClass {
        pub style: u32,
        pub procedure: Option<Procedure>,
        pub class_extra: i32,
        pub window_extra: i32,
        pub instance: *mut c_void,
        pub icon: *mut c_void,
        pub cursor: *mut c_void,
        pub background: *mut c_void,
        pub menu: *mut c_char,
        pub name: *const c_char,
    }
    #[link(name = "user32")]
    unsafe extern "system" {
        pub safe fn AdjustWindowRect(rect: &mut Rect, style: u32, menu: i32) -> i32;
        pub fn CreateWindowExA(
            ex: u32,
            class: *const c_char,
            title: *const c_char,
            style: u32,
            x: i32,
            y: i32,
            width: i32,
            height: i32,
            parent: Hwnd,
            menu: *mut c_void,
            instance: *mut c_void,
            user: *mut c_void,
        ) -> Hwnd;
        pub fn DefWindowProcA(w: Hwnd, message: u32, a: usize, b: isize) -> isize;
        pub safe fn DestroyWindow(w: Hwnd) -> i32;
        pub fn DispatchMessageA(message: &Message) -> isize;
        pub fn EnumDisplaySettingsA(device: *const u8, mode: u32, out: &mut DeviceMode) -> i32;
        pub safe fn GetCapture() -> Hwnd;
        pub safe fn GetClientRect(w: Hwnd, rect: &mut Rect) -> i32;
        pub safe fn GetDC(w: Hwnd) -> *mut c_void;
        pub safe fn GetFocus() -> Hwnd;
        pub safe fn GetMonitorInfoA(monitor: *mut c_void, info: &mut MonitorInfo) -> i32;
        pub fn GetWindowLongPtrA(w: Hwnd, index: i32) -> isize;
        pub safe fn GetWindowThreadProcessId(w: Hwnd, process: Option<&mut u32>) -> u32;
        pub safe fn IsWindow(w: Hwnd) -> i32;
        pub safe fn MapVirtualKeyA(code: u32, kind: u32) -> u32;
        pub safe fn MonitorFromWindow(w: Hwnd, otherwise: u32) -> *mut c_void;
        pub safe fn PeekMessageA(message: &mut Message, w: Hwnd, first: u32, last: u32, remove: u32) -> i32;
        pub fn PostMessageA(w: Hwnd, message: u32, a: usize, b: isize) -> i32;
        pub safe fn RegisterClassA(class: &WndClass) -> u16;
        pub safe fn ReleaseCapture() -> i32;
        pub safe fn ReleaseDC(w: Hwnd, dc: *mut c_void) -> i32;
        pub safe fn SetCapture(w: Hwnd) -> Hwnd;
        pub safe fn SetFocus(w: Hwnd) -> Hwnd;
        pub safe fn SetForegroundWindow(w: Hwnd) -> i32;
        pub fn SetWindowLongPtrA(w: Hwnd, index: i32, value: isize) -> isize;
        pub safe fn SetWindowPos(w: Hwnd, after: Hwnd, x: i32, y: i32, width: i32, height: i32, flags: u32) -> i32;
        pub safe fn ShowWindow(w: Hwnd, how: i32) -> i32;
        pub safe fn TranslateMessage(message: &Message) -> i32;
    }
    #[link(name = "gdi32")]
    unsafe extern "system" {
        pub safe fn CreateSolidBrush(color: u32) -> *mut c_void;
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        pub safe fn GetCurrentThreadId() -> u32;
        pub safe fn GetLastError() -> u32;
        pub safe fn GetModuleHandleA(name: Option<&c_char>) -> *mut c_void;
        pub safe fn IsDBCSLeadByte(byte: u8) -> i32;
        pub fn MultiByteToWideChar(page: u32, flags: u32, bytes: *const u8, count: i32, out: *mut u16, room: i32) -> i32;
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// `w` is null or a `fgo_window` of the calling thread, here and below.
    unsafe fn window<'a>(w: *const Window) -> Option<&'a Window> {
        // SAFETY: the caller's promise; every field is a cell.
        unsafe { w.as_ref() }
    }
    /// # Safety
    /// `out` is null or writable, and stays where it is until `fgo_window_destroy`; `title` is a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_create(out: *mut Window, width: u32, height: u32, title: *const c_char) -> i32 {
        if out.is_null() {
            return 0;
        }
        // SAFETY: the caller's promise.
        unsafe {
            out.write(Window::empty());
            (*out).create([width, height], title).into()
        }
    }
    /// # Safety
    /// As `window`; the sink may be called with `user` until it is replaced.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_set_pointer_sink(w: *const Window, sink: PointerSink, user: *mut c_void) -> Status {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.map_or(Status::Invalid, |w| w.set_pointer_sink(sink, user))
    }
    /// # Safety
    /// As `fgo_window_set_pointer_sink`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_set_input_sink(w: *const Window, sink: InputSink, user: *mut c_void) -> Status {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.map_or(Status::Invalid, |w| w.set_input_sink(sink, user))
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_activate(w: *const Window) -> Status {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.map_or(Status::Invalid, Window::activate)
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_place_interactive(w: *const Window) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.map_or(0, Window::place_interactive)
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_fill_monitor(w: *const Window) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.is_some_and(Window::fill_monitor).into()
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_place_scaled(w: *const Window, width: u32, height: u32, fill: i32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.is_some_and(|w| w.place_scaled([width, height], fill != 0)).into()
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_place_framed(w: *const Window, width: u32, height: u32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.is_some_and(|w| w.place_framed([width, height])).into()
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_set_content(w: *const Window, width: u32, height: u32) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { window(w) } {
            let both = width != 0 && height != 0;
            w.content_w.set(if both { width } else { 0 });
            w.content_h.set(if both { height } else { 0 });
        }
    }
    /// # Safety
    /// As `window`; the others are null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_monitor(
        w: *const Window,
        width: *mut u32,
        height: *mut u32,
        work_width: *mut u32,
        work_height: *mut u32,
        hz: *mut u32,
    ) -> i32 {
        // SAFETY: the caller's promise; the name in `info` ends with a zero.
        unsafe {
            let Some(info) = window(w).and_then(Window::monitor) else { return 0 };
            let ([across, down], [work_across, work_down]) = (info.whole.size(), info.work.size());
            for (to, value) in [(width, across), (height, down), (work_width, work_across), (work_height, work_down)] {
                if let Some(to) = to.as_mut() {
                    *to = value as u32;
                }
            }
            if let Some(hz) = hz.as_mut() {
                let mut mode = DeviceMode { before: [0; 18], size: size_of::<DeviceMode>() as u16, extra: 0, between: [0; 17], picture: [0; 2], flags: 0, frequency: 0, after: [0; 8] };
                let known = EnumDisplaySettingsA(info.device.as_ptr(), ENUM_CURRENT_SETTINGS, &mut mode) != 0 && mode.frequency > 1;
                *hz = if known { mode.frequency } else { 0 };
            }
            1
        }
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_post_key(w: *const Window, code: u32, down: i32) -> Status {
        // SAFETY: the caller's promise.
        unsafe { window(w) }.map_or(Status::Invalid, |w| w.post_key(code, down != 0))
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_window_key_code(position: isize) -> u32 {
        key_code(position)
    }
    /// # Safety
    /// As `window`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_window_destroy(w: *const Window) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { window(w) } {
            w.destroy();
        }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_window_pump() {
        pump();
    }
}
