//! The game's window through SDL3: the only one on Linux, `FGO_HOST_WINDOW=sdl3` on Windows
//! (`src/render/vulkan/vk_window_sdl3.cpp` is the C++ version, and Android's).
//!
//! SDL's sizes and positions are logical; the picture's and the pointer's are physical pixels. A sink may replace itself:
//! the state is cells, never borrowed while one runs.
use crate::{
    Status,
    display_mode::pixels,
    presentation::{self, InputEvent, InputSink, PointerEvent, PointerSink, host, mouse, pointer},
    sdl3::*,
};
use ash::vk;
use std::{
    cell::Cell,
    ffi::{CStr, c_char, c_int, c_void},
    io::Write,
    ptr::{null, null_mut},
};

pub struct Window {
    window: Cell<*mut SdlWindow>,
    id: Cell<u32>,
    video: Cell<bool>,
    /// The picture's size.
    wanted: Cell<[u32; 2]>,
    pointer: Cell<(PointerSink, *mut c_void)>,
    down: Cell<bool>,
    at: Cell<(u16, u16)>,
    input: Cell<(InputSink, *mut c_void)>,
    /// Which of the buttons other than the pointer's are down.
    aux: Cell<u32>,
    closed: Cell<bool>,
    background: Cell<bool>,
    /// The finger that is the pointer.
    finger: Cell<Option<u64>>,
    /// The first ones are logged, to find input problems.
    finger_notes: Cell<u32>,
}

/// One line for the player's log; a closed error output is no reason to stop.
macro_rules! note {
    ($($text:tt)*) => { _ = writeln!(std::io::stderr(), $($text)*) };
}

impl Window {
    fn new() -> Self {
        Self {
            window: Cell::new(null_mut()),
            id: Cell::new(0),
            video: Cell::new(false),
            wanted: Cell::new([0; 2]),
            pointer: Cell::new((None, null_mut())),
            down: Cell::new(false),
            at: Cell::new((0, 0)),
            input: Cell::new((None, null_mut())),
            aux: Cell::new(0),
            closed: Cell::new(false),
            background: Cell::new(false),
            finger: Cell::new(None),
            finger_notes: Cell::new(0),
        }
    }
    fn window(&self) -> Option<*mut SdlWindow> {
        Some(self.window.get()).filter(|w| !w.is_null())
    }

    /* sizes */
    /// Logical, then in pixels; None for a window without any.
    fn sizes(&self) -> ([c_int; 2], [c_int; 2], bool) {
        let ([mut w, mut h], [mut pw, mut ph]) = ([0; 2], [0; 2]);
        // SAFETY: SDL refuses a null window; places for its answers.
        let known = unsafe {
            let logical = SDL_GetWindowSize(self.window.get(), &mut w, &mut h);
            SDL_GetWindowSizeInPixels(self.window.get(), &mut pw, &mut ph) && logical
        };
        ([w, h], [pw, ph], known && w > 0 && h > 0 && pw > 0 && ph > 0)
    }
    fn client(&self) -> [u32; 2] {
        let mut size = [0; 2];
        let [w, h] = &mut size;
        // SAFETY: as in `sizes`.
        let known = self.window().is_some_and(|win| unsafe { SDL_GetWindowSizeInPixels(win, w, h) });
        if known && size[0] > 0 && size[1] > 0 { size.map(|n| n as u32) } else { [0; 2] }
    }
    /// Pixels per logical unit; 0 when SDL does not know.
    fn density(&self) -> f32 {
        // SAFETY: SDL refuses a null window.
        let density = unsafe { SDL_GetWindowPixelDensity(self.window.get()) };
        if density.is_finite() && density > 0.0 { density } else { 0.0 }
    }
    fn logical(&self, size: [u32; 2]) -> [c_int; 2] {
        let scale = Some(self.density()).filter(|&d| d > 0.0).unwrap_or(1.0);
        size.map(|n| (n as f32 / scale).round() as c_int)
    }
    fn flags(&self) -> u64 {
        // SAFETY: SDL refuses a null window.
        unsafe { SDL_GetWindowFlags(self.window.get()) }
    }
    /// The display's scale and the window's sizes in the player's log.
    fn metrics(&self, stage: &str, status: Status) {
        let ([lw, lh], [pw, ph], _) = self.sizes();
        // SAFETY: SDL's mode and name, read at once.
        let (display, driver) = unsafe {
            let mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(self.window.get())).as_ref();
            let driver = SDL_GetCurrentVideoDriver();
            let driver = if driver.is_null() { c"" } else { CStr::from_ptr(driver) };
            (mode.and_then(|m| pixels(m.w, m.h, m.pixel_density.into())).unwrap_or_default(), driver.to_str().unwrap_or_default())
        };
        let driver = if ["x11", "wayland", "windows"].contains(&driver) { driver } else { "other" };
        let ([rw, rh], (dw, dh), density) = (self.wanted.get(), display, self.density());
        let (full, status) = (u8::from(self.flags() & WINDOW_FULLSCREEN != 0), status as u32);
        note!(
            "[fgo.display] stage={stage} driver={driver} render={rw}x{rh} logical={lw}x{lh} pixels={pw}x{ph} display_pixels={dw}x{dh} density={density:.3} fullscreen={full} status={status}"
        );
    }

    /* its life */
    /// # Safety
    /// `title` is a C string.
    unsafe fn create(&self, size: [u32; 2], title: *const c_char) -> bool {
        // SAFETY: plain SDL calls on the window made here.
        unsafe {
            SDL_SetHint(NO_SIGNAL_HANDLERS.as_ptr(), c"1".as_ptr());
            /* shown without taking the focus, and the click that gives it counts */
            SDL_SetHint(c"SDL_WINDOW_ACTIVATE_WHEN_SHOWN".as_ptr(), c"0".as_ptr());
            SDL_SetHint(c"SDL_MOUSE_FOCUS_CLICKTHROUGH".as_ptr(), c"1".as_ptr());
            if !SDL_InitSubSystem(INIT_VIDEO) {
                return false;
            }
            self.video.set(true);
            if !SDL_Vulkan_LoadLibrary(null()) {
                return false;
            }
            self.wanted.set(size);
            let flags = WINDOW_VULKAN | WINDOW_HIGH_PIXEL_DENSITY | WINDOW_HIDDEN;
            let window = SDL_CreateWindow(title, size[0] as c_int, size[1] as c_int, flags);
            self.window.set(window);
            if window.is_null() {
                return false;
            }
            self.id.set(SDL_GetWindowID(window));
            /* measured once the requests are done; a compositor may choose another size */
            let mut synced = SDL_SyncWindow(window);
            let real = self.client();
            if real != [0; 2] && real != size {
                let [w, h] = self.logical(size);
                synced &= SDL_SetWindowSize(window, w, h);
                synced &= SDL_SyncWindow(window);
            }
            self.metrics("created", done(synced));
            /* typed text, without a keyboard on the screen: the menus draw their own for controllers */
            SDL_SetHint(c"SDL_ENABLE_SCREEN_KEYBOARD".as_ptr(), c"0".as_ptr());
            SDL_StartTextInput(window);
            self.place(window, size, false);
            let shown = SDL_ShowWindow(window);
            let synced = SDL_SyncWindow(window);
            self.pump(256);
            self.metrics("placed", done(shown && synced));
        }
        true
    }

    /* its place */
    /// The display's usable area and the sizes of the frame around the client: left + right, top + bottom.
    fn room(&self, window: *mut SdlWindow) -> Option<(Rect, [c_int; 2])> {
        let mut usable = Rect::default();
        // SAFETY: the window is SDL's.
        let display = unsafe { SDL_GetDisplayForWindow(window) };
        // SAFETY: a place for the answer.
        (display != 0 && unsafe { SDL_GetDisplayUsableBounds(display, &mut usable) }).then(|| (usable, borders(window)))
    }
    fn full_screen(&self, window: *mut SdlWindow) -> bool {
        // SAFETY: the window is SDL's; null: the desktop's mode.
        unsafe { SDL_SetWindowFullscreenMode(window, null()) & SDL_SetWindowFullscreen(window, true) }
    }
    fn center(&self, window: *mut SdlWindow, area: Rect, [w, h]: [c_int; 2]) -> bool {
        // SAFETY: the window is SDL's.
        unsafe { SDL_SetWindowSize(window, w, h) & SDL_SetWindowPosition(window, area.x + (area.w - w) / 2, area.y + (area.h - h) / 2) }
    }
    /// Framed in the middle of the usable area when the picture fits, else over the whole display.
    fn place(&self, window: *mut SdlWindow, size: [u32; 2], fill: bool) {
        let Some((area, border)) = self.room(window) else {
            return self.metrics("placed", Status::Unavailable);
        };
        let [w, h] = self.logical(size);
        let mut ok = if fill || w + border[0] > area.w || h + border[1] > area.h {
            self.full_screen(window)
        } else {
            // SAFETY: the window is SDL's.
            let framed = unsafe { SDL_SetWindowFullscreen(window, false) & SDL_SyncWindow(window) };
            self.center(window, area, [w, h]) & framed
        };
        // SAFETY: as above.
        ok &= unsafe { SDL_SyncWindow(window) };
        self.metrics("placed", done(ok));
    }
    /// 0 the first placement, 1 framed (as large as fits, of the same shape), 2 the whole display.
    fn set_mode(&self, mode: u32, size: [u32; 2]) -> Status {
        let Some(window) = self.window().filter(|_| mode <= 2) else { return Status::Invalid };
        let ok = match mode {
            0 => {
                self.place(window, size, false);
                return Status::Ok;
            }
            1 => {
                let Some((area, _)) = self.room(window) else { return Status::Unavailable };
                // SAFETY: the window is SDL's.
                let framed = unsafe { SDL_SetWindowFullscreen(window, false) & SDL_SyncWindow(window) };
                let border = borders(window);
                let room = [area.w - border[0], area.h - border[1]];
                let mut client = self.logical(size);
                if client[0] > room[0] || client[1] > room[1] {
                    let scale = (f64::from(room[0]) / f64::from(client[0])).min(f64::from(room[1]) / f64::from(client[1]));
                    client = client.map(|n| (f64::from(n) * scale) as c_int);
                }
                self.center(window, area, client) & framed
            }
            _ => self.full_screen(window),
        };
        // SAFETY: the window is SDL's.
        let status = done(unsafe { SDL_SyncWindow(window) } & ok);
        self.metrics("mode", status);
        status
    }
    fn activate(&self) -> Status {
        let Some(window) = self.window() else { return Status::Invalid };
        self.place(window, self.wanted.get(), false);
        // SAFETY: the window is SDL's.
        let status = unsafe {
            let ok = SDL_ShowWindow(window) & SDL_RaiseWindow(window) & SDL_SyncWindow(window);
            self.pump(256);
            done(ok && SDL_GetKeyboardFocus() == window)
        };
        self.metrics("activated", status);
        status
    }
    /// The display's and its usable area's size in pixels, and its refresh rate.
    fn monitor(&self) -> Option<([u32; 4], u32)> {
        // SAFETY: SDL's mode, read at once; a place for the area.
        unsafe {
            let display = SDL_GetDisplayForWindow(self.window()?);
            let mode = SDL_GetCurrentDisplayMode(display).as_ref().filter(|_| display != 0)?;
            let (w, h) = pixels(mode.w, mode.h, mode.pixel_density.into())?;
            let mut usable = Rect::default();
            let work = SDL_GetDisplayUsableBounds(display, &mut usable);
            let (ww, wh) = if work { pixels(usable.w, usable.h, mode.pixel_density.into()).unwrap_or_default() } else { (w, h) };
            Some(([w, h, ww, wh], if mode.refresh_rate > 1.0 { mode.refresh_rate.round() as u32 } else { 0 }))
        }
    }

    /* events */
    fn point(&self, kind: u32) {
        let ((sink, user), (x, y)) = (self.pointer.get(), self.at.get());
        if let Some(sink) = sink {
            // SAFETY: the sink came with its user, and is replaced on this thread only.
            unsafe { sink(user, &PointerEvent { kind, x, y }) }
        }
    }
    fn send(&self, kind: u32, code: u32) {
        let (sink, user) = self.input.get();
        if let Some(sink) = sink {
            // SAFETY: as above.
            unsafe { sink(user, &InputEvent { kind, code }) }
        }
    }
    /// Takes a logical position; false: not on the picture. A pointer that is held stays at its edge.
    fn locate(&self, [x, y]: [f32; 2], held: bool) -> bool {
        let ([lw, lh], [pw, ph], true) = self.sizes() else { return false };
        let place = presentation::fit(self.wanted.get(), [pw as u32, ph as u32]);
        let along = |at: f32, pixels: c_int, logical: c_int| f64::from(at) * f64::from(pixels) / f64::from(logical);
        let found = place.pointer(along(x, pw, lw), along(y, ph, lh), held);
        if let Some(at) = found {
            self.at.set(at);
        }
        found.is_some()
    }
    /// The same for a finger, from 0 to 1 over the window.
    fn locate_finger(&self, [x, y]: [f32; 2], held: bool) -> bool {
        let ([w, h], _, _) = self.sizes();
        w > 0 && h > 0 && self.locate([x * w as f32, y * h as f32], held)
    }
    fn pointer_reset(&self) {
        self.finger.set(None);
        if self.down.replace(false) {
            if self.aux.get() == 0 {
                capture(false);
            }
            self.point(pointer::RESET);
        }
    }
    fn button(&self, code: u32, press: bool) {
        let (bit, held) = (1 << (code - mouse::RIGHT), self.aux.get());
        if press == (held & bit != 0) {
            return;
        }
        if press {
            if held == 0 && !self.down.get() {
                capture(true);
            }
            self.aux.set(held | bit);
            self.send(host::KEY_DOWN, code);
        } else {
            self.aux.set(held & !bit);
            self.send(host::KEY_UP, code);
            if self.aux.get() == 0 && !self.down.get() {
                capture(false);
            }
        }
    }
    fn focus_lost(&self) {
        self.pointer_reset();
        if self.aux.replace(0) != 0 {
            capture(false);
        }
        self.send(host::FOCUS_LOST, 0);
    }
    fn left_button(&self, at: [f32; 2], press: bool) {
        let (listens, down) = (self.pointer.get().0.is_some(), self.down.get());
        if press && listens && !down && self.locate(at, false) {
            self.down.set(true);
            capture(true);
            self.point(pointer::DOWN);
        } else if !press && listens && down {
            if !self.locate(at, true) {
                return self.pointer_reset();
            }
            self.down.set(false);
            if self.aux.get() == 0 {
                capture(false);
            }
            self.point(pointer::UP);
        }
    }
    fn finger_event(&self, kind: u32, e: &Finger) {
        let (listens, down, at) = (self.pointer.get().0.is_some(), self.down.get(), [e.x, e.y]);
        let ours = self.finger.get() == Some(e.finger);
        match kind {
            event::FINGER_DOWN => {
                if self.finger_notes.get() < 8 {
                    self.finger_notes.set(self.finger_notes.get() + 1);
                    let (sink, held) = (u8::from(listens), u8::from(down));
                    note!(
                        "[fgo.input] finger down id={} x={:.3} y={:.3} window={}/{} sink={sink} pointer_down={held}",
                        e.finger,
                        e.x,
                        e.y,
                        e.window,
                        self.id.get()
                    );
                }
                if listens && !down && (e.window == 0 || e.window == self.id.get()) && self.locate_finger(at, false) {
                    self.finger.set(Some(e.finger));
                    self.down.set(true);
                    self.point(pointer::DOWN);
                }
            }
            event::FINGER_MOTION if listens && down && ours && self.locate_finger(at, true) => self.point(pointer::MOVE),
            event::FINGER_UP if down && ours => {
                if !self.locate_finger(at, true) {
                    return self.pointer_reset();
                }
                self.finger.set(None);
                self.down.set(false);
                self.point(pointer::UP);
            }
            event::FINGER_CANCELED if ours => self.pointer_reset(),
            _ => {}
        }
    }
    fn handle(&self, e: &Event) {
        let kind = e.kind();
        // SAFETY: each kind of event has the structure read for it.
        unsafe {
            let ours = e.common.window == self.id.get();
            match kind {
                event::QUIT => self.closed.set(true),
                event::CLOSE_REQUESTED if ours => {
                    self.closed.set(true);
                    if presentation::hides_when_closed() {
                        SDL_HideWindow(self.window.get());
                    }
                }
                event::FOCUS_GAINED if ours => self.send(host::FOCUS_GAINED, 0),
                event::FOCUS_LOST if ours => self.focus_lost(),
                event::WILL_ENTER_BACKGROUND | event::DID_ENTER_BACKGROUND if !self.background.get() => {
                    self.background.set(true);
                    self.focus_lost();
                    note!("[fgo.display] stage=background generation=0");
                }
                event::DID_ENTER_FOREGROUND if self.background.get() => {
                    self.background.set(false);
                    self.send(host::FOCUS_GAINED, 0);
                    note!("[fgo.display] stage=foreground generation=0");
                }
                event::FINGER_DOWN | event::FINGER_UP | event::FINGER_MOTION | event::FINGER_CANCELED => self.finger_event(kind, &e.finger),
                /* SDL's scancodes are the codes of host_input.h: USB HID usages */
                event::KEY_DOWN | event::KEY_UP if ours && (1..mouse::RIGHT).contains(&e.key.scancode) => {
                    if kind == event::KEY_UP {
                        self.send(host::KEY_UP, e.key.scancode);
                    } else if !e.key.repeat {
                        self.send(host::KEY_DOWN, e.key.scancode);
                    }
                }
                event::TEXT_INPUT if ours && self.input.get().0.is_some() && !e.text.text.is_null() => {
                    characters(CStr::from_ptr(e.text.text).to_bytes(), |c| self.send(host::TEXT, c));
                }
                event::BUTTON_DOWN | event::BUTTON_UP if ours => {
                    let press = kind == event::BUTTON_DOWN;
                    let code = match e.button.button {
                        1 => return self.left_button([e.button.x, e.button.y], press),
                        2 => mouse::MIDDLE,
                        3 => mouse::RIGHT,
                        4 => mouse::X1,
                        5 => mouse::X2,
                        _ => return,
                    };
                    if self.input.get().0.is_some() {
                        self.button(code, press);
                    }
                }
                event::MOTION if ours && self.pointer.get().0.is_some() && self.down.get() && self.locate([e.motion.x, e.motion.y], true) => {
                    self.point(pointer::MOVE);
                }
                _ => {}
            }
        }
    }
    /// Handles the waiting events, but not the gamepads', which their own module takes.
    fn pump(&self, limit: u32) -> u32 {
        let (mut n, mut e) = (0, Event::default());
        // SAFETY: room for the one event asked for.
        unsafe {
            SDL_PumpEvents();
            for (first, last) in [(0, event::JOYSTICKS - 1), (event::FINGER_DOWN, event::LAST)] {
                while n < limit && SDL_PeepEvents(&mut e, 1, GET_EVENT, first, last) == 1 {
                    self.handle(&e);
                    n += 1;
                }
            }
        }
        n
    }
    fn set_pointer_sink(&self, sink: PointerSink, user: *mut c_void) -> Status {
        if self.window().is_none() {
            return if sink.is_some() { Status::Invalid } else { Status::Ok };
        }
        self.pointer.set((None, null_mut()));
        if self.down.replace(false) && self.aux.get() == 0 {
            capture(false);
        }
        self.at.set((0, 0));
        self.pointer.set((sink, if sink.is_some() { user } else { null_mut() }));
        Status::Ok
    }
    fn set_input_sink(&self, sink: InputSink, user: *mut c_void) -> Status {
        if self.window().is_none() {
            return if sink.is_some() { Status::Invalid } else { Status::Ok };
        }
        self.input.set((None, null_mut()));
        if self.aux.replace(0) != 0 && !self.down.get() {
            capture(false);
        }
        self.input.set((sink, if sink.is_some() { user } else { null_mut() }));
        self.send(if self.flags() & WINDOW_INPUT_FOCUS != 0 { host::FOCUS_GAINED } else { host::FOCUS_LOST }, 0);
        Status::Ok
    }
    /// Queues the event the keyboard or the mouse would have sent.
    fn post_key(&self, code: u32, down: bool) -> Status {
        if self.window().is_none() {
            return Status::Invalid;
        }
        let (mut e, window) = (Event::default(), self.id.get());
        let button = match code {
            mouse::RIGHT => 3,
            mouse::MIDDLE => 2,
            mouse::X1 => 4,
            mouse::X2 => 5,
            1..mouse::RIGHT => 0,
            _ => return Status::Invalid,
        };
        if button != 0 {
            let kind = if down { event::BUTTON_DOWN } else { event::BUTTON_UP };
            e.button = Button { kind, window, button, down, ..Default::default() };
        } else {
            let kind = if down { event::KEY_DOWN } else { event::KEY_UP };
            e.key = Key { kind, window, scancode: code, down, ..Default::default() };
        }
        // SAFETY: a whole event.
        done(unsafe { SDL_PushEvent(&mut e) })
    }
}
impl Drop for Window {
    fn drop(&mut self) {
        // SAFETY: made by `create`, once.
        unsafe {
            if let Some(window) = self.window() {
                SDL_DestroyWindow(window);
            }
            if self.video.get() {
                SDL_QuitSubSystem(INIT_VIDEO);
            }
        }
    }
}
fn done(ok: bool) -> Status {
    if ok { Status::Ok } else { Status::Unavailable }
}
/// The mouse beyond the window while a button is held.
fn capture(on: bool) {
    // SAFETY: a plain call.
    unsafe { SDL_CaptureMouse(on) };
}
fn borders(window: *mut SdlWindow) -> [c_int; 2] {
    let (mut top, mut left, mut bottom, mut right) = (0, 0, 0, 0);
    // SAFETY: the window is SDL's; places for the answers, which stay 0 when it does not know.
    unsafe { SDL_GetWindowBordersSize(window, &mut top, &mut left, &mut bottom, &mut right) };
    [left + right, top + bottom]
}
/// The characters of UTF-8 text that are not controls; broken sequences are left out.
fn characters(mut text: &[u8], mut each: impl FnMut(u32)) {
    while let [first, rest @ ..] = text {
        text = rest;
        let (more, bits) = match first {
            0..0x80 => (0, 0x7f),
            0x80..0xc0 => continue,
            0xc0..0xe0 => (1, 0x1f),
            0xe0..0xf0 => (2, 0x0f),
            0xf0.. => (3, 0x07),
        };
        let follow = text.iter().take(more).take_while(|&&b| b & 0xc0 == 0x80).count();
        let c = text[..follow].iter().fold(u32::from(first & bits), |c, b| c << 6 | u32::from(b & 0x3f));
        text = &text[follow..];
        if follow == more && c >= 0x20 && c != 0x7f {
            each(c);
        }
    }
}

mod ffi {
    use super::*;

    /// Released by `fgo_sdl_window_destroy`.
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_make() -> *mut Window {
        Box::into_raw(Box::new(Window::new()))
    }
    /// # Safety
    /// `w` is a window of `fgo_sdl_window_make` on the thread that made it, here and below; it is not used after this.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sdl_window_destroy(w: *mut Window) {
        // SAFETY: the caller's promise.
        drop(unsafe { Box::from_raw(w) });
    }
    /// # Safety
    /// As above; `title` is a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sdl_window_create(w: &Window, width: u32, height: u32, title: *const c_char) -> bool {
        // SAFETY: the caller's promise.
        unsafe { w.create([width, height], title) }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_client(w: &Window, width: &mut u32, height: &mut u32) {
        [*width, *height] = w.client();
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_minimized(w: &Window) -> bool {
        w.background.get() || w.window().is_some() && w.flags() & WINDOW_MINIMIZED != 0
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_closed(w: &Window) -> bool {
        w.closed.get() || w.window().is_none()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_pump(w: &Window, limit: u32) -> u32 {
        w.pump(limit)
    }
    /// # Safety
    /// The sink may be called with `user` until it is replaced.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sdl_window_set_pointer_sink(w: &Window, sink: PointerSink, user: *mut c_void) -> Status {
        w.set_pointer_sink(sink, user)
    }
    /// # Safety
    /// As `fgo_sdl_window_set_pointer_sink`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sdl_window_set_input_sink(w: &Window, sink: InputSink, user: *mut c_void) -> Status {
        w.set_input_sink(sink, user)
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_activate(w: &Window) -> Status {
        w.activate()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_place(w: &Window, width: u32, height: u32, fill: bool) {
        if let Some(window) = w.window() {
            w.place(window, [width, height], fill);
        }
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_set_mode(w: &Window, mode: u32, width: u32, height: u32) -> Status {
        w.set_mode(mode, [width, height])
    }
    /// The places are null or writable: the display's size, its usable area's, its refresh rate.
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_monitor(
        w: &Window,
        width: Option<&mut u32>,
        height: Option<&mut u32>,
        work_width: Option<&mut u32>,
        work_height: Option<&mut u32>,
        hz: Option<&mut u32>,
    ) -> bool {
        let found = w.monitor();
        if let Some((sizes, rate)) = found {
            for (to, value) in [width, height, work_width, work_height, hz].into_iter().zip(sizes.into_iter().chain([rate])) {
                if let Some(to) = to {
                    *to = value;
                }
            }
        }
        found.is_some()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_sdl_window_post_key(w: &Window, code: u32, down: bool) -> Status {
        w.post_key(code, down)
    }
    /// # Safety
    /// An instance with the extensions SDL asks for, and a place for the surface.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_sdl_window_surface(w: &Window, instance: vk::Instance, out: *mut vk::SurfaceKHR) -> vk::Result {
        // SAFETY: the caller's promise.
        if unsafe { SDL_Vulkan_CreateSurface(w.window.get(), instance, null(), out) } { vk::Result::SUCCESS } else { vk::Result::ERROR_INITIALIZATION_FAILED }
    }
}
