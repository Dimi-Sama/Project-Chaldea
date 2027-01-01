//! A session of the game, from the program's start to its end (contract: `src/guest/boot/executor/session.h`): what the launcher or
//! a script asked for, the Master's save slot, the owned services that stand where the cabinet's were, and the way back. The C
//! side runs the game's code in between and writes the report.
//!
//! Every setting is read before anything is made or locked. What is made is given back in a fixed order, and only when the game's
//! code has let go of it: otherwise it stays until the process ends, and the exit code says so.
use crate::{
    Status,
    arcade_service::{self, Credit, ffi as arcade},
    arcade_storage::{self, Durable, ffi as durable},
    blob::ArcadeStorage,
    boot_display::{self, Display, ffi as display},
    boot_files::{Files, ffi as files},
    cabinet_service::{Cabinet, ffi as cabinet},
    devices::{self, ffi as device},
    display_mode::{RenderMode, ffi as modes},
    engine::{self, Diagnostics},
    game_input::Bindings,
    gamepad::{Gamepad, ffi as pads},
    host,
    local_profile::{self, ffi as profile},
    master_session::ffi as masters,
    network_state,
    profile_store::{Lock, ffi as slots},
    runtime::{Config, Runtime, ffi as runtime},
    settings_store::{ffi as settings, put_environment},
};
use std::{
    ffi::{CStr, CString, c_char, c_int, c_void},
    mem::MaybeUninit,
    path::Path,
    ptr::{null, null_mut},
};

/// Exit codes: a wrong setting; something failed; the end came before the game's own; the slot is in use.
const REFUSED: c_int = 2;
const FAILED: c_int = 1;
const STOPPED: c_int = 3;
const SLOT_IN_USE: c_int = 4;
#[cfg(windows)]
const PLACE_TAKEN: c_int = 5;
const SECOND: u64 = 1_000_000_000;
const TWELVE_HOURS: u64 = 43_200;

/// `fgo_session_desc`
#[repr(C)]
pub struct Description {
    runtime: *mut Runtime,
    work_image: *const c_char,
    output: *const c_char,
    cabinet: *mut Cabinet,
    files: *mut Files,
    display: *mut Display,
    arcade: *mut arcade::Service,
    devices: *mut devices::Service,
    reader: *mut local_profile::Reader,
    master_session: *mut masters::Shared,
    bindings: *const Bindings,
    gamepad: *mut Gamepad,
    language_pack: *const c_char,
    storage: ArcadeStorage,
    timeout_ns: u64,
    local_seed: u32,
    local_summon: u32,
    play: u32,
    click_fixture: u32,
    terms_fixture: u32,
    returning_fixture: u32,
    battle_fixture: u32,
}
/// `fgo_session_result`
#[repr(C)]
#[derive(Default)]
pub struct Ended {
    guest_released: u32,
    destroy_status: u32,
    exit_called: u32,
    exit_code: i32,
    exit_registered: u64,
    exit_completed: u64,
    exit_failed: u64,
    abi_violations: u64,
}
/// `fgo_session_end`
#[repr(C)]
pub struct Summary {
    backend: *const c_char,
    status: u32,
    stopped: u32,
    owners_released: u32,
    free_play: u32,
    device_ready_mask: u32,
    lan_server_count: i32,
    arcade: *const arcade_service::Stats,
    devices: *const devices::ServiceStats,
    reader: *const local_profile::Stats,
    saves: *const arcade_storage::Stats,
}
/// `fgo_session_host`
#[repr(C)]
pub struct Host {
    run: unsafe extern "C" fn(*const Description, *mut Ended) -> u32,
    report: unsafe extern "C" fn(*mut Runtime, *const Summary) -> u32,
    summary: unsafe extern "C" fn(u32, u32),
}

/// Says why, and ends the program with this code.
macro_rules! refuse {
    ($($text:tt)*) => {{ eprintln!($($text)*); return Err(REFUSED) }};
}
fn setting(name: &str) -> Option<String> {
    std::env::var_os(name).map(|v| v.to_string_lossy().into_owned()).filter(|v| !v.is_empty())
}
/// A setting that is 0 or 1.
fn flag(name: &str, otherwise: bool) -> Result<bool, c_int> {
    match setting(name).as_deref() {
        None => Ok(otherwise),
        Some("0") => Ok(false),
        Some("1") => Ok(true),
        Some(_) => refuse!("{name} is 0 or 1."),
    }
}
/// A setting that is one of these, or nothing.
fn one_of(name: &str, choices: &[&str]) -> Result<Option<String>, c_int> {
    let value = setting(name);
    if value.as_deref().is_some_and(|v| !choices.contains(&v)) {
        refuse!("{name} is {}.", choices.join(" or "));
    }
    Ok(value)
}
fn c_text(text: &str) -> CString {
    CString::new(text).unwrap_or_default() /* neither an argument nor a variable holds a NUL */
}
fn pointer(text: &Option<CString>) -> *const c_char {
    text.as_ref().map_or(null(), |t| t.as_ptr())
}

/// How a step before the game went, for the launcher and the scripts; with what the host last said about a file.
fn stage(name: &str, status: Status) {
    eprintln!("portable.startup stage={name} status={} before_guest=1", status as u32);
    if status == Status::Ok {
        return;
    }
    let mut error = MaybeUninit::<host::IoError>::zeroed();
    // SAFETY: room for one; it is numbers and bytes, for which zeros are good.
    let error = unsafe {
        host::ffi::fgo_host_io_error_get(error.as_mut_ptr());
        error.assume_init()
    };
    if let Some(line) = error.describe(status) {
        eprintln!("portable.host_io stage={name} {line}");
    }
}
/// The same for what is made in several steps: the first failure stays.
fn check(status: Status) -> Result<(), Status> {
    if status == Status::Ok { Ok(()) } else { Err(status) }
}

unsafe extern "C" fn diagnostic(_: *mut c_void, severity: u32, message: *const c_char) {
    // SAFETY: the runtime gives a C string.
    eprintln!("[{severity}] {}", unsafe { CStr::from_ptr(message) }.to_string_lossy());
}
unsafe extern "C" fn save_read(user: *mut c_void, key: *const c_char, out: *mut c_void, capacity: u64, bytes: *mut u64) -> u32 {
    // SAFETY: `user` is the runtime, which outlives the store (`give_back`); the rest is the store's promise.
    unsafe { runtime::fgo_runtime_save_read(user.cast(), key, out.cast(), capacity, bytes) as u32 }
}
unsafe extern "C" fn save_write(user: *mut c_void, key: *const c_char, data: *const c_void, bytes: u64) -> u32 {
    // SAFETY: the same.
    unsafe { runtime::fgo_runtime_save_replace(user.cast(), key, data.cast(), bytes) as u32 }
}
unsafe extern "C" fn clock(_: *mut c_void) -> u64 {
    runtime::fgo_runtime_monotonic_ns()
}
/// The number of a new local profile: random, not made from anything of this PC. 0: there is no randomness.
unsafe extern "C" fn entropy(_: *mut c_void) -> u64 {
    #[cfg(windows)]
    {
        unsafe extern "C" {
            fn rand_s(value: *mut u32) -> c_int;
        }
        let mut halves = [0u32; 2];
        // SAFETY: each is writable.
        if halves.iter_mut().any(|half| unsafe { rand_s(half) } != 0) {
            return 0;
        }
        u64::from(halves[0]) << 32 | u64::from(halves[1])
    }
    #[cfg(not(windows))]
    {
        let mut bytes = [0; 8];
        let read = std::fs::File::open("/dev/urandom").and_then(|mut f| std::io::Read::read_exact(&mut f, &mut bytes));
        if read.is_err() { 0 } else { u64::from_ne_bytes(bytes) }
    }
}

/// What the program was started with.
struct Arguments {
    backend: String,
    game: String,
    data: String,
    output: String,
}
/// Everything that was asked for, checked.
struct Wanted {
    vulkan: bool,
    click: bool,
    terms: bool,
    returning: bool,
    battle: bool,
    play: bool,
    bindings: Option<Bindings>,
    gamepad: String,
    free_play: bool,
    timeout_ns: u64,
    /// One slot for the whole session, or the root of the slots among which the player chooses in the game.
    slot: Option<String>,
    slots: Option<String>,
    local_profile: bool,
    present_delay_ns: u64,
    local_summon: bool,
}
impl Wanted {
    fn read(backend: &str) -> Result<Self, c_int> {
        let vulkan = backend == "vulkan";
        let (click, terms) = (flag("FGO_PORTABLE_OWNED_CLICK", false)?, setting("FGO_PORTABLE_OWNED_TERMS").as_deref() == Some("1"));
        let returning = flag("FGO_PORTABLE_OWNED_RETURNING", false)?;
        if returning && terms {
            refuse!("Fresh and returning input fixtures are mutually exclusive.");
        }
        let (play, battle) = (flag("FGO_PORTABLE_PLAY", false)?, flag("FGO_PORTABLE_OWNED_BATTLE", false)?);
        if play && battle {
            refuse!("A play session and the battle validation fixture are mutually exclusive.");
        }
        let gamepad = one_of("FGO_GAMEPAD", &["auto", "sdl3", "xinput", "none"])?.unwrap_or("auto".into());
        /* a play session lasts until its window is closed, at most twelve hours */
        let most = if play { TWELVE_HOURS } else { 3600 };
        let seconds = setting("FGO_BOOT_SECONDS").and_then(|v| v.trim().parse().ok()).filter(|s| (10..=most).contains(s));
        let slot = setting("FGO_PORTABLE_PROFILE_DIR");
        let front_end = flag("FGO_PC_FRONTEND", true)?;
        let slots = setting("FGO_PORTABLE_PROFILES_ROOT").filter(|_| slot.is_none() && front_end);
        if slots.is_some() {
            if !vulkan && setting("FGO_PC_UI").as_deref() == Some("overlay") {
                refuse!("FGO_PC_UI=overlay needs the Vulkan renderer (backend vulkan): its compositor draws that menu.");
            }
            if terms || returning {
                refuse!("The PC front end does not combine with the registration / returning test fixtures.");
            }
        }
        let local_profile = one_of("FGO_PORTABLE_LOCAL_PROFILE", &["auto", "off"])?.as_deref() != Some("off");
        /* how long the card reader waits: with the menu, the player has already chosen */
        let usual = if slots.is_some() { 300 } else { 3000 };
        let Some(delay) = setting("FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS").map_or(Some(usual), |v| v.trim().parse().ok()).filter(|ms| *ms <= 600_000u64) else {
            refuse!("FGO_PORTABLE_LOCAL_PROFILE_DELAY_MS is 0..600000.");
        };
        Ok(Self {
            vulkan,
            click,
            terms,
            returning,
            battle,
            play,
            bindings: bindings()?,
            gamepad,
            free_play: flag("FGO_PORTABLE_FREE_PLAY", true)?,
            timeout_ns: seconds.unwrap_or(if play { TWELVE_HOURS } else { 60 }) * SECOND,
            slot,
            slots,
            local_profile,
            present_delay_ns: delay * 1_000_000,
            local_summon: setting("FGO_PORTABLE_LOCAL_SUMMON").as_deref() == Some("1"),
        })
    }
}
/// FGO_INPUT_CONFIG: the keys and buttons (`game_input.h` has the syntax). The defaults stay for every name it does not have.
fn bindings() -> Result<Option<Bindings>, c_int> {
    const MOST: usize = 16384;
    let Some(path) = setting("FGO_INPUT_CONFIG") else { return Ok(None) };
    let Ok(text) = std::fs::read(&path) else { refuse!("FGO_INPUT_CONFIG: cannot open \"{path}\".") };
    if text.len() > MOST {
        refuse!("FGO_INPUT_CONFIG: file larger than {MOST} bytes.");
    }
    match Bindings::default().parse(&text) {
        Ok(bindings) => Ok(Some(bindings)),
        Err((line, reason)) => refuse!("FGO_INPUT_CONFIG \"{path}\": line {line}: {reason}."),
    }
}
/// The graphics settings that the runtime applies itself, unless the launcher or a script set them already.
fn graphics_settings() {
    let (file, launcher) = (setting("FGO_SETTINGS_FILE"), setting("FGO_LAUNCHER_CONFIG"));
    let (file_c, launcher_c) = (file.as_deref().map(c_text), launcher.as_deref().map(c_text));
    /* a trial of new settings whose last start never got far is taken back before anything reads them */
    let mut note = [0u8; 256];
    // SAFETY: null or C strings, and a buffer of this size.
    if unsafe { settings::fgo_settings_boot_guard(pointer(&file_c), pointer(&launcher_c), note.as_mut_ptr(), note.len()) } != 0 {
        let note = CStr::from_bytes_until_nul(&note).unwrap_or_default().to_string_lossy();
        eprintln!("portable.settings {note}");
        put_environment("FGO_INGAME_NOTICE", Some(&note));
    }
    /* recovery: this start only, nothing saved changes, and the menu shows the saved values */
    if setting("FGO_GRAPHICS_SAFE").as_deref() == Some("1") {
        for name in [
            "FGO_RENDER_MODE",
            "FGO_VK_UPSCALER",
            "FGO_UPSCALER_QUALITY",
            "FGO_VK_UPSCALER_SHARPNESS",
            "FGO_VK_SCALER",
            "FGO_VK_FSR_SHARPNESS",
            "FGO_HIGH_FPS",
            "FGO_VK_PRESENT",
            "FGO_RENDER_SCALE",
            "FGO_TAA_SWITCH",
        ] {
            put_environment(name, None);
        }
        eprintln!("portable.settings FGO_GRAPHICS_SAFE=1: graphics start with the platform defaults (settings file not read for graphics, nothing changed)");
        put_environment("FGO_INGAME_NOTICE", Some("Safe graphics start: the saved graphics settings were not applied this time."));
    } else if let Some(file) = &file_c {
        let mut values = MaybeUninit::uninit();
        // SAFETY: a C string; the first call fills what the second reads. No other thread runs yet.
        unsafe {
            settings::fgo_settings_load(values.as_mut_ptr(), file.as_ptr(), null());
            settings::fgo_settings_environment(values.as_ptr(), 1);
        }
    }
}
/// 1440p on a display that has it, on which a 1080p picture would be blurred; 4K is for the player to choose.
#[cfg(windows)]
fn automatic(display: Option<[u32; 2]>) -> &'static str {
    display.filter(|[w, h]| *w >= 2560 && *h >= 1440).map_or("hdtv1080", |_| "wqhd")
}
/// The game's own display mode for this session (FGO_RENDER_MODE).
fn render_mode(vulkan: bool) -> Result<(u32, u32), c_int> {
    let asked = setting("FGO_RENDER_MODE");
    #[cfg(windows)]
    let asked = asked.filter(|name| name != "auto").or_else(|| Some(if vulkan { automatic(crate::window_win32::primary_display()) } else { "hdtv1080" }.into()));
    let request = asked.as_deref().unwrap_or("auto");
    let select = |request: &str, (width, height): (u32, u32)| {
        let mut mode = MaybeUninit::<RenderMode>::uninit();
        // SAFETY: a C string, and room for the answer, which is there with `Ok`.
        unsafe { check(modes::fgo_render_mode_select(c_text(request).as_ptr(), width, height, mode.as_mut_ptr())).map(|()| mode.assume_init()) }
    };
    let measure = || {
        let mut pixels = (0, 0);
        // SAFETY: two writable numbers.
        check(unsafe { modes::fgo_display_pixels(&mut pixels.0, &mut pixels.1) }).map(|()| pixels)
    };
    let measured = if request == "auto" && vulkan { measure() } else { Err(Status::Unavailable) };
    let pixels = measured.unwrap_or_default();
    let Ok(mut mode) = select(request, pixels) else {
        refuse!("FGO_RENDER_MODE: expected auto, hdtv720, wxga3, hdtv1080, wqhd or uhd.");
    };
    // SAFETY (here and below): a name of the table of modes.
    let name = |mode: &RenderMode| unsafe { CStr::from_ptr(mode.name) }.to_string_lossy();
    /* OpenGL shows a picture at its own size only: one that is larger than the display would lose its edges */
    if !vulkan
        && mode.width > 1920
        && let Ok(display) = measure()
        && (mode.width > display.0 || mode.height > display.1)
    {
        eprintln!(
            "[fgo.display] stage=mode requested={} exceeds the display {}x{} under OpenGL (no scaled presentation): the original mode that fits is used",
            name(&mode),
            display.0,
            display.1
        );
        if let Ok(fits) = select("auto", display) {
            mode = fits;
        }
    }
    let source = match (request, &asked, measured) {
        ("auto", _, Ok(_)) => "auto",
        ("auto", ..) => "fallback",
        (_, None, _) => "default",
        _ => "explicit",
    };
    eprintln!(
        "[fgo.display] stage=mode requested={request} selected={} source={source} display_pixels={}x{} probe_status={}",
        name(&mode),
        pixels.0,
        pixels.1,
        measured.err().unwrap_or(Status::Ok) as u32
    );
    Ok((mode.width, mode.height))
}
/// The language pack, which is only read: FGO_LANGUAGE=en, FGO_LANGUAGE_PACK or the installation's own.
struct Language {
    pack: Option<CString>,
    game_font: bool,
    /// The names of the pack's files that were not made for this copy of the game: the game's own are used.
    kept: Option<CString>,
}
impl Language {
    fn read(game: &str) -> Result<Self, c_int> {
        let game_font = setting("FGO_LANGUAGE_FONT").as_deref() != Some("pack");
        if one_of("FGO_LANGUAGE", &["ja", "en"])?.as_deref() != Some("en") {
            return Ok(Self { pack: None, game_font, kept: None });
        }
        let separator = std::path::MAIN_SEPARATOR;
        let pack = setting("FGO_LANGUAGE_PACK").unwrap_or_else(|| format!("{game}{separator}Localization{separator}en-fgoac"));
        if !Path::new(&pack).join("rom").is_dir() {
            refuse!("FGO_LANGUAGE=en: no language pack at \"{pack}\" (a directory with rom inside is expected; set FGO_LANGUAGE_PACK).");
        }
        eprintln!("language: English pack \"{pack}\" (rom files and executable text; voices stay the original Japanese)");
        eprintln!(
            "language: {}",
            if game_font {
                "the game's own font (SEGA-Skip B) is kept; FGO_LANGUAGE_FONT=pack uses the pack's"
            } else {
                "the pack's font is used (FGO_LANGUAGE_FONT=pack)"
            }
        );
        let kept = setting("FGO_LANGUAGE_KEEP").and_then(|list| Some((std::fs::read(&list).ok()?, list)));
        let kept = kept.map(|(mut names, list)| {
            names.truncate(65535);
            names.truncate(names.iter().position(|&b| b == 0).unwrap_or(names.len()));
            eprintln!("language: the game's own file is kept for the names in \"{list}\"");
            CString::new(names).unwrap_or_default()
        });
        Ok(Self { pack: Some(c_text(&pack)), game_font, kept })
    }
}

/// What a session is made of, each null until it is made.
struct Session {
    runtime: *mut Runtime,
    cabinet: *mut Cabinet,
    saves: *mut Durable,
    arcade: *mut arcade::Service,
    devices: *mut devices::Service,
    files: *mut Files,
    display: *mut Display,
    gamepad: *mut Gamepad,
    reader: *mut local_profile::Reader,
    profile: *mut local_profile::Identity,
    masters: *mut masters::Shared,
    lock: *mut Lock,
    slot: *mut Durable,
    /// Where the Master's records are.
    storage: ArcadeStorage,
    seed: u32,
}
const NO_STORAGE: ArcadeStorage = ArcadeStorage { user: null_mut(), read: None, write: None };

// SAFETY (all of `Session`): every pointer is null or what the module that made it gave, and is given back once; everything is on
// the one main thread; texts are C strings that live as long as the call, or as the session where the contract asks for it.
impl Session {
    const NONE: Self = Self {
        runtime: null_mut(),
        cabinet: null_mut(),
        saves: null_mut(),
        arcade: null_mut(),
        devices: null_mut(),
        files: null_mut(),
        display: null_mut(),
        gamepad: null_mut(),
        reader: null_mut(),
        profile: null_mut(),
        masters: null_mut(),
        lock: null_mut(),
        slot: null_mut(),
        storage: NO_STORAGE,
        seed: 0,
    };

    fn open_gamepad(&mut self, w: &Wanted) -> Result<(), c_int> {
        let name = c_text(&w.gamepad);
        let made = unsafe {
            if w.battle { pads::fgo_gamepad_create_controlled(&mut self.gamepad) } else { pads::fgo_gamepad_create_named(name.as_ptr(), &mut self.gamepad) }
        };
        if made != Status::Ok {
            let why = if w.gamepad == "sdl3" && pads::fgo_gamepad_sdl3_available() == 0 {
                " (this build has no SDL3: scripts/fetch-sdl3.sh, then configure with FGO_SDL3_ROOT)"
            } else {
                ""
            };
            refuse!("gamepad backend \"{}\" unavailable{why}.", w.gamepad);
        }
        Ok(())
    }
    /// The Master's slot, locked for the life of the process, before there is a window: a slot in use starts nothing. The game never
    /// makes a slot.
    fn open_slot(&mut self, dir: &str) -> Result<(), c_int> {
        let path = c_text(dir);
        let locked = unsafe { slots::fgo_profile_lock_acquire(path.as_ptr(), &mut self.lock) };
        stage("profile-lock", locked);
        match locked {
            Status::Ok => {}
            Status::Unavailable => {
                eprintln!("profile slot in use: another process holds the lock of \"{dir}\". No save was touched.");
                return Err(SLOT_IN_USE);
            }
            other => refuse!("FGO_PORTABLE_PROFILE_DIR: \"{dir}\" is not an existing slot directory given as an absolute path (status {}).", other as u32),
        }
        let opened = unsafe { slots::fgo_profile_storage_open(path.as_ptr(), &mut self.slot, &mut self.storage) };
        if opened != Status::Ok {
            unsafe { slots::fgo_profile_lock_release(self.lock) };
            refuse!("profile slot \"{dir}\": the save store cannot be opened (status {}).", opened as u32);
        }
        eprintln!("profile slot: Master records in \"{dir}\" (writer lock held)");
        Ok(())
    }
    /// The cabinet's own records, and the service that answers for the cabinet. It has no identity and authenticates nothing.
    fn open_cabinet(&mut self, w: &Wanted, (width, height): (u32, u32)) -> Result<(), Status> {
        const NO_PROVIDER: u32 = 3;
        unsafe {
            let d = cabinet::Desc { interface_version: 1, provider_mode: NO_PROVIDER, external_provider_label: null() };
            check(cabinet::fgo_cabinet_service_create(&d, &mut self.cabinet))?;
            let host = durable::CHost { interface_version: 1, user: self.runtime.cast(), read_file: Some(save_read), replace_durable: Some(save_write) };
            let d = durable::Desc { interface_version: 1, payload_schema: 1, profile: c"cabinet".as_ptr(), max_blob_bytes: 0, host };
            let mut storage = NO_STORAGE;
            let made = durable::fgo_arcade_durable_create(&d, &mut self.saves, &mut storage);
            stage("cabinet-store", made);
            check(made)?;
            /* free play: a PC has no coins. The game's own credit setting for it, one credit for a game */
            let credit = if w.free_play { Credit { version: 1, coin_to_credit: 1, free_play: 1, game_cost: 1 } } else { Credit::default() };
            let d = arcade::LocalDesc {
                interface_version: 1,
                boot_clock: runtime::fgo_runtime_monotonic_ns() | 1,
                player_count: 1,
                language: c"".as_ptr(),
                game_id: c"SDEJ".as_ptr(),
                display_width: width,
                display_height: height,
                storage,
                monotonic_ns: Some(clock),
                clock_user: null_mut(),
                network: network_state::Desc::OFFLINE,
                credit_configuration: credit,
                local_play_session: 1,
                local_free_play: w.free_play.into(),
            };
            Status::check(arcade::fgo_arcade_local_create(&d, &mut self.arcade))?;
            if self.slot.is_null() {
                self.storage = storage;
            }
        }
        Ok(())
    }
    /// The card reader: of the one Master of this session, or of the one that the player chooses in the menu.
    fn open_reader(&mut self, w: &Wanted) -> Result<(), Status> {
        let policy = profile::CPolicy { interface_version: 1, present_delay_ns: w.present_delay_ns };
        if let Some(root) = &w.slots {
            let root = c_text(root);
            let made = unsafe {
                check(profile::fgo_local_reader_create_unbound(&policy, &mut self.reader)).and_then(|()| {
                    let d = masters::Desc {
                        interface_version: 1,
                        profiles_root: root.as_ptr(),
                        reader: self.reader,
                        entropy: Some(entropy),
                        entropy_user: null_mut(),
                    };
                    check(masters::fgo_master_session_create(&d, &mut self.masters, &mut self.storage))
                })
            };
            stage("pc-frontend", made.err().unwrap_or(Status::Ok));
            return made.inspect_err(|e| eprintln!("PC front end unavailable: status {}", *e as u32));
        }
        if !w.local_profile {
            return Ok(());
        }
        let d = profile::Desc { interface_version: 1, storage: self.storage, entropy: Some(entropy), entropy_user: null_mut() };
        let mut who = local_profile::Identity::default();
        let made = unsafe {
            let opened = profile::fgo_local_profile_open(&d, &mut self.profile);
            stage("profile-open", opened);
            check(opened)
                .and_then(|()| check(profile::fgo_local_profile_identity(self.profile, &mut who)))
                .and_then(|()| check(profile::fgo_local_reader_create(&who, &policy, &mut self.reader)))
        };
        self.seed = who.profile_id;
        made.inspect_err(|e| eprintln!("local profile unavailable: status {}", *e as u32))
    }
    /// The cabinet's devices: a touch panel, of which nothing is pressed yet.
    fn open_devices(&mut self, (width, height): (u32, u32)) -> Result<(), Status> {
        unsafe {
            let (input, deck) = (runtime::fgo_runtime_input(self.runtime), runtime::fgo_runtime_deck(self.runtime));
            check(device::fgo_input_feed(input, &devices::Touches { sequence: 1, ..Default::default() }))?;
            check(device::fgo_deck_publish(deck, &devices::Cards { sequence: 1, ..Default::default() }))?;
            let d = devices::ServiceDesc {
                interface_version: 1,
                device_mask: 1, /* the touch panel */
                touch_width: width,
                touch_height: height,
                led_mask: u64::MAX,
                input,
                deck,
                set_owned_leds: None,
                print_owned_image: None,
                output_user: null_mut(),
            };
            check(device::fgo_device_service_create(&d, &mut self.devices))
        }
    }
    fn start_runtime(&self) -> Result<(), Status> {
        let mut status = unsafe { runtime::fgo_runtime_start(self.runtime) };
        for _ in 0..16 {
            if status != Status::Unavailable {
                break;
            }
            status = unsafe { runtime::fgo_runtime_poll(self.runtime) };
        }
        stage("runtime-start", status);
        check(status)
    }
    /// The game's files. On Windows the game is told where it really is; elsewhere a name such as Windows has.
    fn open_files(&mut self, game: &CStr, output: &str, language: &Language) -> Result<(), Status> {
        let [state, cache, log] = ["state", "cache", "log"].map(|name| c_text(&format!("{output}/{name}")));
        let elsewhere = c_text(&setting("FGO_GUEST_APP_ROOT").unwrap_or("C:\\FGOA\\App".into()));
        let d = files::Description {
            data: game.as_ptr(),
            state: state.as_ptr(),
            cache: cache.as_ptr(),
            log: log.as_ptr(),
            guest_app: if cfg!(windows) { game.as_ptr() } else { elsewhere.as_ptr() },
            language: pointer(&language.pack),
            language_keeps_game_font: language.game_font.into(),
            language_kept: pointer(&language.kept),
        };
        let made = unsafe { files::fgo_boot_files_create(&d, &mut self.files) };
        stage("file-provider", made);
        check(made)
    }
    fn open_display(&mut self, (width, height): (u32, u32)) -> Result<(), Status> {
        const WINDOWED: u32 = 1;
        let mut s = engine::Surface::default();
        let (surface, made) = unsafe {
            let surface = engine::fgo_device_surface_info(runtime::fgo_runtime_graphics(self.runtime), &mut s);
            let d = boot_display::Desc { version: 1, runtime: self.runtime, client_width: width, client_height: height, mode: WINDOWED };
            (surface, display::fgo_boot_display_create(&d, &mut self.display))
        };
        eprintln!(
            "[fgo.display] stage=boot status={} surface_status={surface} backend={} render={}x{} pixels={}x{} scaled={} presentable={} windowed={}",
            made as u32, s.backend, s.render_width, s.render_height, s.client_width, s.client_height, s.scaled_presentation, s.presentable, s.windowed
        );
        stage("boot-display", made);
        check(made).inspect_err(|e| eprintln!("boot display {width}x{height} unavailable (status {}); see measured display diagnostics above", *e as u32))
    }
}

/// The counters at the end, taken before what counts is given back.
#[derive(Default)]
struct Counts {
    arcade: arcade_service::Stats,
    lan_servers: i32,
    devices: devices::ServiceStats,
    ready: u32,
    reader: local_profile::Stats,
    saves: arcade_storage::Stats,
    slot: arcade_storage::Stats,
}
/// Gives one thing back if everything before it could be.
fn release<T>(released: &mut bool, thing: &mut *mut T, destroy: impl FnOnce(*mut T) -> bool) {
    if *released && !thing.is_null() {
        if destroy(*thing) {
            *thing = null_mut();
        } else {
            *released = false;
        }
    }
}
impl Session {
    /// Everything but the runtime, when the game's code is gone (`released`); whether that is so for all of it.
    fn give_back(&mut self, mut released: bool) -> (bool, Counts) {
        let mut c = Counts { lan_servers: -1, ..Default::default() };
        let r = &mut released;
        let good = |status: Status| status == Status::Ok;
        unsafe {
            release(r, &mut self.display, |p| good(display::fgo_boot_display_destroy(p)));
            release(r, &mut self.files, |p| files::fgo_boot_files_destroy(p) == 0);
            release(r, &mut self.cabinet, |p| good(cabinet::fgo_cabinet_service_destroy(p)));
            if !self.arcade.is_null() {
                arcade::fgo_arcade_service_stats_get(self.arcade, &mut c.arcade);
                let mut machine = MaybeUninit::uninit();
                if arcade::fgo_arcade_service_machine(self.arcade, machine.as_mut_ptr()) == 0 {
                    c.lan_servers = machine.assume_init().lan_install.server_count;
                }
            }
            if !self.devices.is_null() {
                const READY: u32 = 2;
                device::fgo_device_service_stats_get(self.devices, &mut c.devices);
                for id in 0..5 {
                    let mut state = MaybeUninit::uninit();
                    if good(device::fgo_device_service_status(self.devices, id, state.as_mut_ptr())) && state.assume_init().state == READY {
                        c.ready |= 1 << id;
                    }
                }
            }
            release(r, &mut self.devices, |p| good(device::fgo_device_service_destroy(p)));
            release(r, &mut self.arcade, |p| arcade::fgo_arcade_service_destroy(p) == 0);
            if !self.reader.is_null() {
                profile::fgo_local_reader_stats_get(self.reader, &mut c.reader);
            }
            /* the game was closed with a Master still chosen: the time played is kept, then the slot is let go */
            release(r, &mut self.masters, |p| {
                masters::fgo_master_session_unbind(p, runtime::fgo_runtime_monotonic_ns());
                masters::fgo_master_session_destroy(p);
                true
            });
            release(r, &mut self.reader, |p| {
                profile::fgo_local_reader_destroy(p);
                true
            });
            release(r, &mut self.profile, |p| {
                profile::fgo_local_profile_close(p);
                true
            });
            release(r, &mut self.gamepad, |p| {
                pads::fgo_gamepad_destroy(p);
                true
            });
            if !self.saves.is_null() {
                durable::fgo_arcade_durable_stats_get(self.saves, &mut c.saves);
            }
            release(r, &mut self.saves, |p| good(durable::fgo_arcade_durable_destroy(p)));
            if !self.slot.is_null() {
                slots::fgo_profile_storage_stats(self.slot, &mut c.slot);
            }
            release(r, &mut self.slot, |p| {
                slots::fgo_profile_storage_close(p);
                true
            });
            release(r, &mut self.lock, |p| {
                slots::fgo_profile_lock_release(p);
                true
            });
        }
        (released, c)
    }
}

/// One session; its exit code (`session.h`), as an error when it ended before there was a runtime.
fn session(a: &Arguments, host: &Host) -> Result<c_int, c_int> {
    #[cfg(windows)]
    if !super::program::hold() {
        eprintln!("the game's place in memory is not free");
        return Err(PLACE_TAKEN);
    }
    graphics_settings();
    let w = Wanted::read(&a.backend)?;
    let Some(folder) = a.game.rfind(['\\', '/']).map(|end| &a.game[..end]) else { refuse!("the game is given with its folder.") };
    let language = Language::read(folder)?;
    let (game, folder, output, data) = (c_text(&a.game), c_text(folder), c_text(&a.output), c_text(&a.data));

    let mut config = Config::default();
    // SAFETY: C strings, and room for one.
    let read = unsafe { runtime::fgo_runtime_config_load(data.as_ptr(), c"runtime.cfg".as_ptr(), &mut config) };
    if read != Status::Ok {
        stage("runtime-config", read);
        return Err(FAILED);
    }
    let size = render_mode(w.vulkan)?;
    const OPENGL: u32 = 1;
    const VULKAN: u32 = 3;
    (config.width, config.height) = size;
    config.backend = if w.vulkan { VULKAN } else { OPENGL };

    let mut s = Session::NONE;
    s.open_gamepad(&w)?;
    if let Some(slot) = &w.slot {
        s.open_slot(slot)?;
    }
    if let Some(root) = &w.slots {
        let path = c_text(root);
        // SAFETY: a C string.
        let made = unsafe { host::ffi::fgo_host_directory(path.as_ptr(), 1) };
        if made != Status::Ok {
            refuse!("FGO_PORTABLE_PROFILES_ROOT: \"{root}\" is not an absolute directory that can be created (status {}).", made as u32);
        }
        eprintln!("PC front end: Master slots in \"{root}\"; no Master is bound until the player chooses one");
    }
    let d = runtime::Desc {
        data_root: data.as_ptr(),
        writable_root: output.as_ptr(),
        config,
        diagnostics: Diagnostics { write: Some(diagnostic), user: null_mut() },
        capture: None,
        capture_user: null_mut(),
        startup_timeout_ns: 10 * SECOND,
    };
    // SAFETY: a complete description, whose texts are there during the call.
    let made = unsafe { runtime::fgo_runtime_create(&d, &mut s.runtime) };
    stage("runtime-create", made);
    if made != Status::Ok {
        s.give_back(true);
        return Err(FAILED);
    }

    let ready = s
        .open_cabinet(&w, size)
        .and_then(|()| s.open_reader(&w))
        .and_then(|()| s.open_devices(size))
        .and_then(|()| s.start_runtime())
        .and_then(|()| s.open_files(&folder, &a.output, &language))
        .and_then(|()| s.open_display(size));
    let mut ended = Ended { guest_released: 1, ..Default::default() };
    let status = match ready {
        Err(status) => status as u32,
        Ok(()) => {
            let d = Description {
                runtime: s.runtime,
                work_image: game.as_ptr(),
                output: output.as_ptr(),
                cabinet: s.cabinet,
                files: s.files,
                display: s.display,
                arcade: s.arcade,
                devices: s.devices,
                reader: s.reader,
                master_session: s.masters,
                bindings: w.bindings.as_ref().map_or(null(), |b| b),
                gamepad: s.gamepad,
                language_pack: pointer(&language.pack),
                storage: s.storage,
                timeout_ns: w.timeout_ns,
                local_seed: s.seed,
                local_summon: (w.local_summon && !s.reader.is_null()).into(),
                play: w.play.into(),
                click_fixture: w.click.into(),
                terms_fixture: w.terms.into(),
                returning_fixture: w.returning.into(),
                battle_fixture: w.battle.into(),
            };
            // SAFETY: all of it lives until the game's code is gone, or until the process ends.
            unsafe { (host.run)(&d, &mut ended) }
        }
    };

    let (released, counts) = s.give_back(ended.guest_released != 0);
    if w.slot.is_some() {
        let c = &counts.slot;
        eprintln!(
            "profile slot: {} record reads, {} writes committed, {} recovered from the older generation, {} host errors",
            c.reads, c.committed, c.recovered, c.host_errors
        );
    }
    // SAFETY: the runtime is there until it is destroyed below, when nothing uses it any more.
    unsafe {
        let stopped = if released { runtime::fgo_runtime_stop(s.runtime) } else { Status::Unavailable };
        /* Vulkan may have fallen back to OpenGL */
        let used = runtime::fgo_runtime_configuration(s.runtime).as_ref().map_or(config.backend, |c| c.backend);
        let summary = Summary {
            backend: if used == VULKAN { c"vulkan" } else { c"gl" }.as_ptr(),
            status,
            stopped: stopped as u32,
            owners_released: released.into(),
            free_play: w.free_play.into(),
            device_ready_mask: counts.ready,
            lan_server_count: counts.lan_servers,
            arcade: &counts.arcade,
            devices: &counts.devices,
            reader: &counts.reader,
            saves: &counts.saves,
        };
        let written = (host.report)(s.runtime, &summary);
        let destroyed = if released { runtime::fgo_runtime_destroy(s.runtime) } else { Status::Unavailable };
        (host.summary)(status, destroyed as u32);
        let clean = released && written == 0 && stopped == Status::Ok && destroyed == Status::Ok && ended.destroy_status == 0;
        if !clean || status != Status::Unavailable as u32 {
            return Ok(FAILED);
        }
        /* the game left through its own exit(0), and every one of its exit functions ran: a normal end */
        let own = ended.exit_called != 0 && ended.exit_code == 0 && ended.exit_failed == 0 && ended.exit_completed == ended.exit_registered;
        if own && ended.abi_violations == 0 {
            println!(
                "PORTABLE session ended normally: the game called exit(0), {} of {} exit functions completed, runtime released",
                ended.exit_completed, ended.exit_registered
            );
            return Ok(0);
        }
        Ok(STOPPED)
    }
}

/// # Safety
/// `argv` holds `argc` C strings; `host` is complete. Called once, by the program's `main`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_session_main(argc: c_int, argv: *const *const c_char, host: *const Host) -> c_int {
    // SAFETY: the caller's promise.
    let (arguments, host) = unsafe {
        let texts = std::slice::from_raw_parts(argv, argc as usize).iter().map(|&a| CStr::from_ptr(a).to_string_lossy().into_owned());
        (texts.collect::<Vec<_>>(), &*host)
    };
    let a = match arguments.as_slice() {
        [_, profile, backend, game, data, output] if profile == "portable" && (backend == "gl" || backend == "vulkan") => {
            Arguments { backend: backend.clone(), game: game.clone(), data: data.clone(), output: output.clone() }
        }
        _ => {
            eprintln!("usage: portable gl|vulkan <the game's ago.exe> <data folder> <output folder>");
            return REFUSED;
        }
    };
    let run = move || session(&a, host).unwrap_or_else(|code| code);
    if cfg!(windows) {
        return run(); /* the program is linked with a main thread that is large enough */
    }
    /* the translated code's frames are deep: 256 MB of stack, as on Windows */
    std::thread::scope(|scope| match std::thread::Builder::new().stack_size(256 << 20).spawn_scoped(scope, run) {
        Ok(thread) => thread.join().unwrap_or(FAILED),
        Err(_) => {
            eprintln!("cannot start the main thread with a 256 MiB stack");
            FAILED
        }
    })
}
#[cfg(all(test, windows))]
mod tests {
    #[test]
    fn the_picture_follows_the_display() {
        let of = |w, h| super::automatic(Some([w, h]));
        assert_eq!([of(2560, 1440), of(3440, 1440), of(3840, 2160)], ["wqhd"; 3]);
        assert_eq!([of(1920, 1080), of(1920, 1200), of(2560, 1080), super::automatic(None)], ["hdtv1080"; 4]);
    }
}
