//! The PC's menu inside the game (contract: `src/guest/boot/executor/guest_menu.h`): what it asks of the saves, the loading
//! screen before it, its picture under the other layers, and the Master that the game's own registration made.
//!
//! The front end calls the functions of `asked` while it is borrowed: none of them may call it back.
use super::eh::machine::Memory;
use crate::{
    Status,
    blob::{ArcadeStorage, put_text},
    engine::Layer,
    local_master::{Master, NAME_BYTES},
    master_create::Name,
    master_session::ffi as sessions,
    pc_frontend::view::{self, Shared as FrontEnd},
    profile_store::{self, ID_BYTES, Info, PATH_BYTES, Profiles, State},
};
use std::{
    cell::{Cell, OnceCell},
    ffi::{CStr, CString, c_char, c_int, c_void},
    fmt::Arguments,
    ptr::null_mut,
};

const IMAGE: u64 = 0x1_4000_0000;
/// The player's record: the name (a text of the game's), a flag, the gender.
const RECORD: u64 = IMAGE + 0x1c9_2b10;
/// The task that reads the game's data when it starts; its state is at +0x110.
const DATA_TASK: u64 = IMAGE + 0x1c7_bd08;
/// `FGO_FRONTEND_NO_STATE`
const NO_STATE: u32 = u32::MAX;
/// `FGO_FRONTEND_STARTING`
const STARTING: u32 = 1;
/// `FGO_OVERLAY_LAYERS`
const LAYERS: usize = 4;
/// The menu's windows open with an animation, which the loading screen hides; and how long it waits for them at most.
const SETTLE_NS: u64 = 400_000_000;
const GIVE_UP_NS: u64 = 25_000_000_000;

/// `fgo_menu_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    stage: unsafe extern "C" fn(*const c_char),
    passes: unsafe extern "C" fn() -> u32,
    presents: unsafe extern "C" fn() -> u64,
    now: unsafe extern "C" fn() -> u64,
    date: unsafe extern "C" fn() -> u64,
    read: unsafe extern "C" fn(u64, *mut c_void, u32) -> u32,
    mode: unsafe extern "C" fn(*mut [u32; 2]) -> u32,
    reader: unsafe extern "C" fn(u32),
    begin: unsafe extern "C" fn(u32),
    end: unsafe extern "C" fn(),
    registration: unsafe extern "C" fn(*const c_char, u32),
    check_name: unsafe extern "C" fn(*const c_char),
    open_settings: unsafe extern "C" fn(),
    quit: unsafe extern "C" fn(),
    ui_event: unsafe extern "C" fn(u32),
    selector: unsafe extern "C" fn() -> u64,
    windows: unsafe extern "C" fn() -> u32,
    session: *mut sessions::Shared,
    master: *const ArcadeStorage,
    card_entry: *const u64,
    screens: u32,
}
// SAFETY (all of them): `fgo_menu_create`'s caller promises that the host's functions can be called and its pointers read.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn stage(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.stage)(line.as_ptr()) }
    }
    fn passes(&self) -> u32 {
        unsafe { (self.passes)() }
    }
    fn presents(&self) -> u64 {
        unsafe { (self.presents)() }
    }
    fn now(&self) -> u64 {
        unsafe { (self.now)() }
    }
    fn date(&self) -> u64 {
        unsafe { (self.date)() }
    }
    fn mode(&self) -> Option<[u32; 2]> {
        let mut mode = [0; 2];
        unsafe { (self.mode)(&mut mode) != 0 }.then_some(mode)
    }
    fn get<const N: usize>(&self, at: u64) -> Option<[u8; N]> {
        let mut bytes = [0; N];
        unsafe { (self.read)(at, bytes.as_mut_ptr().cast(), N as u32) != 0 }.then_some(bytes)
    }
    fn get32(&self, at: u64) -> Option<u32> {
        self.get(at).map(u32::from_le_bytes)
    }
    /// The card reader is asked by other threads of the game too.
    fn with_reader<R>(&self, act: impl FnOnce() -> R) -> R {
        unsafe { (self.reader)(1) };
        let result = act();
        unsafe { (self.reader)(0) };
        result
    }
    fn root(&self) -> &CStr {
        unsafe { CStr::from_ptr(sessions::fgo_master_session_root(self.session)) }
    }
    fn new_slot(&self) -> Result<String, Status> {
        let mut id = [0; ID_BYTES];
        let made = unsafe { sessions::fgo_master_session_create_slot(self.session, self.date(), &mut id) };
        Status::check(made as u32).map(|()| text(&id))
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// Up to its NUL.
fn text(bytes: &[u8]) -> String {
    String::from_utf8_lossy(bytes.split(|c| *c == 0).next().unwrap_or_default()).into_owned()
}

/// The loading screen, from the first image until the menu is really there. Nothing in it is timed but its end when the menu's
/// windows never open: then the front end's own menu takes over.
#[derive(Default)]
struct Loading {
    over: Cell<bool>,
    shown: Cell<bool>,
    /// When the game had left its start, and when the menu was there.
    started: OnceCell<u64>,
    menu: OnceCell<u64>,
}

/// `fgo_menu`
pub struct Menu {
    host: Host,
    loading: Loading,
    /// This session's Master was kept.
    kept: Cell<bool>,
    /// `FGO_PC_FRONTEND_COVER=0`: a test wants to see the game's screens that the menu would hide.
    bare: OnceCell<bool>,
}
impl Menu {
    /// The start's next step, once per image.
    fn load(&self, front: *mut FrontEnd, layers: bool, now: u64) {
        let Self { host, loading, .. } = self;
        if loading.over.get() {
            return;
        }
        // SAFETY: `front` is the caller's front end (`fgo_menu_present`).
        let (tell, started) =
            (|on: c_int, state| unsafe { view::fgo_frontend_loading(front, on, state) }, unsafe { view::fgo_frontend_game_started(front) } != 0);
        if !layers {
            /* there is nothing to show it with */
            loading.over.set(true);
            return tell(0, NO_STATE);
        }
        let pass = host.passes();
        if started && loading.started.set(now.max(1)).is_ok() {
            host.stage(format_args!("portable.startup stage=game-started pass={pass}"));
        }
        // SAFETY: see `Host`.
        let menu_up = if host.screens == 1 { unsafe { (host.windows)() != 0 } } else { started };
        if menu_up {
            _ = loading.menu.set(now.max(1));
        }
        let since = |moment: &OnceCell<u64>, passed: u64| moment.get().is_some_and(|at| now.wrapping_sub(*at) >= passed);
        let settled = menu_up && since(&loading.menu, SETTLE_NS);
        if settled || started && since(&loading.started, GIVE_UP_NS) {
            loading.over.set(true);
            tell(0, NO_STATE);
            let [why, note] = if settled {
                ["the PC menu is up", ""]
            } else {
                ["gave up waiting for the menu windows", " (the menu windows did not open; the front end's own menu is shown)"]
            };
            host.stage(format_args!("portable.startup stage=main-menu-ready pass={pass}{note}"));
            say!(host, "portable.loading screen ended: {why} present={} pass={pass}", host.presents());
            return;
        }
        let task = || host.get(DATA_TASK).map(u64::from_le_bytes).filter(|task| *task != 0).and_then(|task| host.get32(task + 0x110));
        tell(1, if started { NO_STATE } else { task().unwrap_or(NO_STATE) });
    }
    /// The front end learns where the game is.
    fn follow(&self, front: *mut FrontEnd, now: u64) {
        let host = &self.host;
        // SAFETY: as in `load`.
        let phase = || unsafe { view::fgo_frontend_get_phase(front) };
        let before = phase();
        let mode = host.mode();
        let [main, sub] = mode.unwrap_or_default();
        // SAFETY: the same.
        unsafe { view::fgo_frontend_game(front, now, mode.is_some().into(), main, sub) };
        let covered = || mode.is_some() && main == 2 && phase() == STARTING;
        /* what the game's selector covers can be seen when it is through (18), and as soon as Mash welcomes a new Master (7,
        with the registration at its state 4 or later): before that there is only the arcade's card reader */
        let mut selected = false;
        if covered() {
            // SAFETY: see `Host`.
            let selector = Some(unsafe { (host.selector)() }).filter(|at| *at != 0).and_then(|at| host.get32(at + 0x20));
            // SAFETY: as in `load`.
            unsafe { view::fgo_frontend_progress(front, selector.unwrap_or(NO_STATE)) };
            // SAFETY: see `Host`.
            let registration = unsafe { *host.card_entry };
            selected = selector == Some(18) || selector == Some(7) && registration != 0 && host.get32(registration + 0x80).is_some_and(|state| state >= 4);
        }
        let bare = *self.bare.get_or_init(|| std::env::var_os("FGO_PC_FRONTEND_COVER").is_some_and(|v| v == "0"));
        if selected || bare && covered() {
            // SAFETY: as in `load`.
            unsafe { view::fgo_frontend_session_ready(front, now) };
        }
        let after = phase();
        if after != before {
            let mut state = [0; 700];
            // SAFETY: the same.
            unsafe { view::fgo_frontend_describe(front, state.as_mut_ptr(), state.len()) };
            let (state, present, pass) = (text(&state), host.presents(), host.passes());
            say!(host, "portable.frontend phase {before} -> {after} (game mode {main}/{sub}) present={present} pass={pass} | {state}");
        }
    }
    fn present(&self, front: *mut FrontEnd, now: u64, layers: bool, [w, h]: [u32; 2], frame: &mut Frame) {
        // SAFETY (all of them): as in `load`.
        let visible = unsafe { view::fgo_frontend_visible(front) } != 0;
        if visible || self.host.presents().is_multiple_of(15) {
            self.follow(front, now);
        }
        self.load(front, layers, now);
        let (mut menu, mut bar) = (Layer::NONE, Layer::NONE);
        unsafe { view::fgo_frontend_present(front, now, w, h, &mut menu) };
        if menu.w == 0 || self.host.screens >= 2 {
            return;
        }
        if unsafe { view::fgo_frontend_is_loading(front) } != 0 {
            unsafe { view::fgo_frontend_present_bar(front, now, w, h, &mut bar) };
            if !self.loading.shown.replace(true) {
                self.host.stage(format_args!("portable.startup stage=loading-screen pass={} view={w}x{h}", self.host.passes()));
            }
        }
        frame.put_under(&[menu, bar][..if bar.w == 0 { 1 } else { 2 }]);
    }

    /// The game's registration has made a Master: they are kept, even if the player leaves before their first card.
    fn master(&self, memory: Memory) {
        let host = &self.host;
        // SAFETY: see `Host`.
        let task = unsafe { *host.card_entry };
        if self.kept.get() || task == 0 || memory.get::<u32>(task + 0x80) != 9 {
            return;
        }
        self.kept.set(true);
        let (flag, gender) = (memory.get::<u8>(RECORD), memory.get::<u32>(RECORD + 0x88));
        let [size, room] = [0x70, 0x78].map(|o| memory.get::<u64>(RECORD + o));
        let name = ((1..=NAME_BYTES as u64).contains(&size) && (size..0x1000).contains(&room)).then(|| {
            let at = if room >= 16 { memory.get(RECORD + 0x60) } else { RECORD + 0x60 };
            let bytes: Vec<u8> = (at..at + size).map(|at| memory.get(at)).collect();
            bytes.split(|c| *c == 0).next().unwrap_or_default().to_vec()
        });
        let shown = name.as_deref().map_or("(unreadable)".into(), String::from_utf8_lossy);
        say!(host, "portable.master_record flag={flag} gender={gender} name_size={size} name_cap={room} name_bytes={shown}");
        // SAFETY: the same.
        let store = unsafe { &*host.master };
        if store.read.is_none() || store.write.is_none() {
            return say!(host, "portable.master_record: no local storage bound; nothing saved");
        }
        let saved = name.as_ref().ok_or(Status::Invalid).and_then(|name| Master::save_provisional(store, name, gender));
        let back = Master::load(store);
        let matches = matches!((&back, &name), (Ok(back), Some(name)) if back.name() == name.as_slice());
        let status = |failed: Option<Status>| failed.unwrap_or(Status::Ok) as u32;
        let [saved, read, was] = [status(saved.err()), status(back.as_ref().err().copied()), u32::from(saved == Ok(true))];
        let [gender, registration, cards] = back.map_or([0; 3], |m| [m.gender.into(), m.registration.into(), m.card_count.into()]);
        say!(
            host,
            "portable.master_record: provisional save status={saved} kept_registered={was}; reload status={read} name_matches={} gender={gender} registration={registration} cards={cards}",
            u32::from(matches)
        );
    }

    /// A session with this save. The player is told why not.
    fn play(&self, id: &CStr) -> Result<(), (Status, &'static str)> {
        let host = &self.host;
        let (shown, pass) = (id.to_string_lossy(), host.passes());
        let mut binding = sessions::Binding::none();
        // SAFETY: see `Host`; the reader is held, as the session wants it.
        let bound = host.with_reader(|| unsafe { sessions::fgo_master_session_bind(host.session, id.as_ptr(), host.now(), host.date(), &mut binding) });
        if bound != Status::Ok {
            say!(host, "portable.frontend.bind refused slot={shown} status={} pass={pass}", bound as u32);
            let why = match bound {
                Status::Unavailable => "The save is in use by another game process, or it no longer exists.",
                Status::Invalid => "The save does not verify; it was not opened and nothing was changed.",
                _ => "The save could not be opened.",
            };
            return Err((bound, why));
        }
        self.kept.set(false);
        let sessions::Binding { profile_id, info, backup, .. } = binding;
        // SAFETY: see `Host`.
        unsafe { (host.begin)(profile_id) };
        let backup = Some(text(&backup)).filter(|b| !b.is_empty()).unwrap_or("(unchanged)".into());
        let (state, cards) = (info.state() as u32, info.cards());
        say!(host, "portable.frontend.bind slot={shown} state={state} cards={cards} local-profile={profile_id:08x} session-backup={backup} pass={pass}");
        Ok(())
    }
    /// A new Master, in a new save or in one that has none yet: one that is there is never overwritten.
    fn create_master(&self, slot: Option<&CStr>, name: &CStr, look: u32) -> Result<CString, (Status, &'static str)> {
        let host = &self.host;
        let mut field = Name::default();
        let good = name.to_str().is_ok_and(|name| matches!(field.insert_text(name), (1.., None)) && field.check().is_ok());
        if look > 1 || !good {
            return Err((Status::Invalid, "The name or appearance is not valid."));
        }
        let id = match slot {
            Some(slot) => {
                let root = host.root().to_str().unwrap_or_default();
                let info = slot.to_str().map_err(|_| Status::Invalid).and_then(|slot| Profiles::at(root)?.inspect(slot));
                match info.map_err(|e| (e, "The chosen save cannot be read."))?.state() {
                    State::Empty | State::Provisional => slot.to_owned(),
                    _ => return Err((Status::Invalid, "The chosen save already holds a Master; it was not changed.")),
                }
            }
            None => {
                let id = host.new_slot().map_err(|e| (e, "A new save could not be created in the profiles folder."))?;
                CString::new(id).unwrap_or_default()
            }
        };
        self.play(&id)?;
        // SAFETY: see `Host`.
        unsafe { (host.registration)(name.as_ptr(), look) };
        let (new, look) = (if slot.is_some() { "" } else { " (new)" }, if look == 0 { "male" } else { "female" });
        let [id_text, name] = [&id, name].map(|t: &CStr| t.to_string_lossy());
        say!(host, "portable.pc_registration armed: slot={id_text}{new} name=\"{name}\" look={look} pass={}", host.passes());
        Ok(id)
    }
}

/// `fgo_overlay_frame`
#[repr(C)]
pub struct Frame {
    count: u32,
    layer: [Layer; LAYERS],
}
impl Frame {
    /// These come first; what has no room above them is left out.
    fn put_under(&mut self, layers: &[Layer]) {
        let extra = layers.len();
        let kept = (self.count as usize).min(LAYERS - extra);
        self.layer.copy_within(..kept, extra);
        self.layer[..extra].copy_from_slice(layers);
        self.count = (kept + extra) as u32;
    }
}

/// What the front end asks (`fgo_frontend_host`).
mod asked {
    use super::*;

    /// # Safety
    /// Every function here: `user` is the menu of `open`, the texts are C strings, and the buffers have the sizes that
    /// `pc_frontend.h` gives them.
    unsafe fn menu<'a>(user: *mut c_void) -> &'a Menu {
        // SAFETY: the caller's.
        unsafe { &*user.cast::<Menu>() }
    }
    /// # Safety
    /// `out` is writable for `room` bytes.
    unsafe fn tell(out: *mut c_char, room: usize, text: &str) {
        // SAFETY: the caller's.
        put_text(unsafe { std::slice::from_raw_parts_mut(out.cast(), room) }, text.as_bytes());
    }
    unsafe extern "C" fn list(user: *mut c_void, out: *mut Info, capacity: u32, count: *mut u32) -> u32 {
        // SAFETY: see `menu`.
        unsafe { profile_store::ffi::fgo_profile_list(menu(user).host.root().as_ptr(), out, capacity, count) as u32 }
    }
    unsafe extern "C" fn play(user: *mut c_void, id: *const c_char, why: *mut c_char, room: usize) -> u32 {
        // SAFETY: see `menu`.
        unsafe {
            let Err((status, reason)) = menu(user).play(CStr::from_ptr(id)) else { return Status::Ok as u32 };
            tell(why, room, reason);
            status as u32
        }
    }
    unsafe extern "C" fn create(user: *mut c_void, id: *mut c_char) -> u32 {
        // SAFETY: see `menu`.
        let Menu { host, .. } = unsafe { menu(user) };
        let made = host.new_slot();
        // SAFETY: the same.
        unsafe { tell(id, ID_BYTES, made.as_deref().unwrap_or_default()) };
        let status = made.as_ref().err().copied().unwrap_or(Status::Ok) as u32;
        say!(host, "portable.frontend.create status={status} slot={}", made.as_deref().unwrap_or("-"));
        status
    }
    unsafe extern "C" fn create_master(
        user: *mut c_void,
        slot: *const c_char,
        name: *const c_char,
        look: u32,
        out: *mut c_char,
        why: *mut c_char,
        room: usize,
    ) -> u32 {
        // SAFETY: see `menu`.
        unsafe {
            let slot = if slot.is_null() { None } else { Some(CStr::from_ptr(slot)).filter(|s| !s.is_empty()) };
            let name = if name.is_null() { c"" } else { CStr::from_ptr(name) };
            match menu(user).create_master(slot, name, look) {
                Ok(id) => tell(out, ID_BYTES, &id.to_string_lossy()),
                Err((status, reason)) => {
                    tell(why, room, reason);
                    return status as u32;
                }
            }
        }
        Status::Ok as u32
    }
    unsafe extern "C" fn remove(user: *mut c_void, id: *const c_char, place: *mut c_char, room: usize) -> u32 {
        let mut moved = vec![0; PATH_BYTES];
        // SAFETY: see `menu`.
        let (Menu { host, .. }, id) = unsafe { (menu(user), CStr::from_ptr(id)) };
        // SAFETY: the archive's name fits in `PATH_BYTES`.
        let status = unsafe { profile_store::ffi::fgo_profile_archive(host.root().as_ptr(), id.as_ptr(), host.date(), moved.as_mut_ptr().cast()) } as u32;
        let moved = text(&moved);
        // SAFETY: see `menu`.
        unsafe { tell(place, room, &moved) };
        let shown = if moved.is_empty() { "-" } else { &moved };
        say!(host, "portable.frontend.delete slot={} status={status} moved to {shown}", id.to_string_lossy());
        status
    }
    unsafe extern "C" fn session_ended(user: *mut c_void) {
        // SAFETY: see `menu`.
        let Menu { host, .. } = unsafe { menu(user) };
        // SAFETY: see `Host`; the id is copied before the session lets it go.
        let id = unsafe { CStr::from_ptr(sessions::fgo_master_session_bound(host.session)) }.to_string_lossy().into_owned();
        // SAFETY: the same.
        host.with_reader(|| unsafe { sessions::fgo_master_session_unbind(host.session, host.now()) });
        // SAFETY: the same.
        unsafe { (host.end)() };
        say!(host, "portable.frontend.session_ended slot={id} released pass={}", host.passes());
    }
    unsafe extern "C" fn open_settings(user: *mut c_void) {
        // SAFETY: see `menu`.
        unsafe { (menu(user).host.open_settings)() }
    }
    unsafe extern "C" fn quit(user: *mut c_void) {
        // SAFETY: see `menu`.
        let Menu { host, .. } = unsafe { menu(user) };
        // SAFETY: see `Host`.
        unsafe { (host.quit)() };
        say!(host, "portable.quit requested from the main menu (Exit Game)");
    }
    unsafe extern "C" fn check_name(user: *mut c_void, name: *const c_char) {
        // SAFETY: see `menu`.
        unsafe { (menu(user).host.check_name)(name) }
    }
    unsafe extern "C" fn ui_event(user: *mut c_void, event: u32) {
        // SAFETY: see `menu`.
        unsafe { (menu(user).host.ui_event)(event) }
    }
    pub fn all(user: *mut c_void) -> view::Host {
        view::Host {
            user,
            list: Some(list),
            play: Some(play),
            create: Some(create),
            remove: Some(remove),
            session_ended: Some(session_ended),
            open_settings: Some(open_settings),
            quit: Some(quit),
            check_name: Some(check_name),
            create_master: Some(create_master),
            ui_event: Some(ui_event),
        }
    }
}

mod exports {
    use super::*;

    /// # Safety
    /// The host's functions and pointers are what `guest_menu.h` says, until `fgo_menu_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_menu_create(host: *const Host) -> *mut Menu {
        // SAFETY: the caller's.
        let host = unsafe { *host };
        Box::into_raw(Box::new(Menu { host, loading: Loading::default(), kept: Cell::new(false), bare: OnceCell::new() }))
    }
    /// # Safety
    /// `menu` is from `fgo_menu_create`, and neither it nor its front end is used afterwards; or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_menu_destroy(menu: *mut Menu) {
        if !menu.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(menu) });
        }
    }
    /// # Safety
    /// `menu` is from `fgo_menu_create`, used by one thread, and has a session; the texts are C strings.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_menu_open(menu: *mut Menu, platform: *const c_char, build: *const c_char) -> *mut FrontEnd {
        // SAFETY: the caller's.
        unsafe {
            let asks = view::Desc { platform, build, profiles_root: (*menu).host.root().as_ptr(), host: asked::all(menu.cast()) };
            let front = view::fgo_frontend_create(&asks);
            if front.is_null() {
                return null_mut();
            }
            view::fgo_frontend_loading(front, 1, NO_STATE);
            front
        }
    }
    /// # Safety
    /// See `fgo_menu_open`; `front` is from it, and `frame` is the image's.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_menu_present(menu: *const Menu, front: *mut FrontEnd, now: u64, layers: u32, view_w: u32, view_h: u32, frame: *mut Frame) {
        // SAFETY: the caller's.
        unsafe { (*menu).present(front, now, layers != 0, [view_w, view_h], &mut *frame) }
    }
    /// # Safety
    /// See `fgo_menu_open`; the game's image is there.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_menu_master(menu: *const Menu) {
        // SAFETY: the caller's.
        unsafe { (*menu).master(Memory::open()) }
    }
}
