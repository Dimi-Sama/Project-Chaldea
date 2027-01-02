//! Starting the game and following it from evidence: the runner's stderr milestones, its exit code and its session
//! report. Behaviour of `apps/launcher/launcher_core.c` (Windows) and `apps/launcher-qt/native_process.cpp` (Linux) for
//! START GAME: no Master is chosen here, the game's own menu lists and binds the slots of the profiles folder.
use super::{
    config::{Config, Layout, SESSIONS_SUFFIX, clean, slashes},
    english, game, hosted,
    ini::replace_file,
    settings::Settings,
    upscalers::{self, Kind},
};
use std::{
    fs::{self, File},
    io::{self, Read, Seek, SeekFrom},
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

#[derive(Clone, Debug, PartialEq)]
pub enum StartError {
    /// A file or directory that must exist does not.
    Missing(&'static str, String),
    /// A path that is not usable (relative, or a writable directory inside the game).
    BadPath(&'static str, String),
    Io(String),
}

/// Loading steps, from the runner's `portable.startup stage=` lines.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Stage {
    Starting,
    Graphics,
    GameData,
    /// The game window shows its own loading screen: the launcher steps aside.
    HandedOver,
    Ready,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Clean = 1,
    ExitFault = 2,
    Stopped = 3,
    StartFailed = 4,
    Crashed = 5,
    SlotInUse = 6,
}
impl Outcome {
    pub fn from_number(n: u32) -> Option<Self> {
        [Self::Clean, Self::ExitFault, Self::Stopped, Self::StartFailed, Self::Crashed, Self::SlotInUse].into_iter().find(|o| *o as u32 == n)
    }
    pub fn is_problem(self) -> bool {
        self != Self::Clean
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Ended {
    pub outcome: Outcome,
    pub exit_code: i32,
    pub session: PathBuf,
    /// The operation the runtime stopped at, or the last diagnostic lines.
    pub detail: String,
}

/// Set by the launcher or never passed on: an inherited value of these does not reach the game.
const CLEARED: &[&str] = &[
    "FGO_PORTABLE_OWNED_CLICK", "FGO_PORTABLE_OWNED_TERMS", "FGO_PORTABLE_OWNED_RETURNING", "FGO_PORTABLE_OWNED_BATTLE",
    "FGO_PORTABLE_OWNED_TAPS", "FGO_PORTABLE_OWNED_GP_OPTION", "FGO_PORTABLE_MASTER_SEED", "FGO_PORTABLE_PROFILE_DIR",
    "FGO_PC_FRONTEND", "FGO_INPUT_CONFIG", "FGO_PERF", "FGO_FRAME_RATE", "FGO_RENDER_MODE", "FGO_VK_SCALER", "FGO_VK_UPSCALER",
    "FGO_UPSCALER_QUALITY", "FGO_VK_PRESENT", "FGO_HIGH_FPS", "FGO_SHADOW_RESOLUTION", "FGO_BLOOM", "FGO_DEPTH_OF_FIELD",
    "FGO_MOTION_BLUR", "FGO_TAA", "FGO_VK_DEVICE", "FGO_AUDIO", "FGO_GAME_CODE",
];

fn inside(path: &str, root: &str) -> bool {
    let fold = |s: &str| if cfg!(windows) { s.to_lowercase() } else { s.to_owned() };
    let (path, root) = (fold(path), fold(root));
    path == root || path.strip_prefix(root.trim_end_matches('/')).is_some_and(|rest| rest.starts_with('/'))
}
fn overlaps(a: &str, b: &str) -> bool {
    inside(a, b) || inside(b, a)
}

/// Normalised locations of one launch.
#[derive(Clone, Debug, Default)]
pub struct Places {
    pub runner: String,
    pub image: String,
    pub data: String,
    pub sessions: String,
    pub output: String,
    pub profiles: String,
    pub shader_cache: String,
}

fn shader_cache_dir(sessions: &str, fgo_cache: Option<String>, xdg_cache: Option<String>, home: Option<String>) -> String {
    let nonempty = |v: Option<String>| v.filter(|s| !s.is_empty());
    nonempty(fgo_cache)
        .or_else(|| nonempty(xdg_cache).map(|d| format!("{d}/fgo-arcade-portable/shaders")))
        .or_else(|| nonempty(home).map(|h| format!("{h}/.cache/fgo-arcade-portable/shaders")))
        .unwrap_or_else(|| format!("{sessions}/shader-cache"))
}

/// Everything that can be refused before a process exists. Creates nothing.
pub fn check(cfg: &Config) -> Result<Places, StartError> {
    let file = |what, path: &str| if Path::new(path).is_file() { Ok(slashes(&clean(Path::new(path)))) } else { Err(StartError::Missing(what, path.to_owned())) };
    let runner = file("runner", &cfg.runner)?;
    let image = file("image", &cfg.image)?;
    if !Path::new(&cfg.data).is_dir() {
        return Err(StartError::Missing("data", cfg.data.clone()));
    }
    if !cfg.input_config.is_empty() {
        file("input_config", &cfg.input_config)?;
    }
    let absolute = |what, path: &str| if Path::new(path).is_absolute() { Ok(slashes(&clean(Path::new(path)))) } else { Err(StartError::BadPath(what, path.to_owned())) };
    let data = slashes(&clean(Path::new(&cfg.data)));
    let sessions = absolute("sessions", &cfg.sessions)?;
    let profiles = absolute("profiles", &cfg.profiles)?;
    let Some(output) = sessions.strip_suffix(SESSIONS_SUFFIX).filter(|o| !o.is_empty()).map(str::to_owned) else {
        return Err(StartError::BadPath("sessions", sessions));
    };
    let shader_cache = if cfg!(windows) || hosted::data().is_some() {
        format!("{sessions}/shader-cache")
    } else {
        let var = |n: &str| std::env::var(n).ok();
        let cache = shader_cache_dir(&sessions, var("FGO_SHADER_CACHE"), var("XDG_CACHE_HOME"), var("HOME"));
        absolute("shader cache", &cache)?
    };
    /* the game's files and the packaged data are only ever read */
    let game = slashes(Path::new(&image).parent().unwrap_or(Path::new("/")));
    for (what, path) in [("sessions", &sessions), ("profiles", &profiles), ("shader cache", &shader_cache)] {
        if overlaps(path, &game) || overlaps(path, &data) {
            return Err(StartError::BadPath(what, path.clone()));
        }
    }
    if overlaps(&profiles, &sessions) || overlaps(&profiles, &shader_cache) {
        return Err(StartError::BadPath("profiles", profiles));
    }
    Ok(Places { runner, image, data, sessions, output, profiles, shader_cache })
}

pub fn environment(cfg: &Config, set: &Settings, layout: &Layout, at: &Places) -> Vec<(&'static str, String)> {
    let native = |path: &str| if cfg!(windows) { path.replace('/', "\\") } else { path.to_owned() };
    let mut env: Vec<(&'static str, String)> = vec![
        ("FGO_OUTPUT_ROOT", at.output.clone()),
        ("FGO_PORTABLE_PLAY", "1".into()),
        ("FGO_PORTABLE_LOCAL_SUMMON", "1".into()),
        ("FGO_BOOT_FRAMES", "0".into()),
        ("FGO_BOOT_STARTUP_PASSES", "0".into()),
        ("FGO_BOOT_UNWIND_SELFTEST", "0".into()),
        ("FGO_PORTABLE_PROFILES_ROOT", at.profiles.clone()),
        ("FGO_GAMEPAD", cfg.gamepad.clone()),
        ("FGO_LANGUAGE", cfg.language.clone()),
        ("FGO_SHADER_CACHE", at.shader_cache.clone()),
        ("FGO_SETTINGS_FILE", native(&slashes(&layout.settings()))),
        ("FGO_LAUNCHER_CONFIG", native(&slashes(&layout.config))),
        ("FGO_AUDIO_VOLUME", set.volume.to_string()),
    ];
    let mut put = |on: bool, name, value: &str| {
        if on {
            env.push((name, value.to_owned()));
        }
    };
    put(!cfg.input_config.is_empty(), "FGO_INPUT_CONFIG", &cfg.input_config);
    put(!set.sound, "FGO_AUDIO", "off");
    if cfg.language == "en"
        && let Some((pack, kept)) = english::in_use(cfg)
    {
        put(true, "FGO_LANGUAGE_PACK", &native(&slashes(&clean(&pack))));
        if let Some(list) = kept {
            put(true, "FGO_LANGUAGE_KEEP", &native(&slashes(&clean(&list))));
        }
    }
    if let Some(code) = game::code(cfg, layout) {
        put(true, "FGO_GAME_CODE", &native(&slashes(&code)));
    }
    /* above 60 the game keeps its 60 Hz simulation and renders at that rate */
    let high = set.target_fps > 60;
    put(high, "FGO_HIGH_FPS", &set.target_fps.to_string());
    put(high, "FGO_VK_PRESENT", "mailbox");
    put(set.vsync && !high, "FGO_VK_PRESENT", "fifo");
    put(set.shadows != "default", "FGO_SHADOW_RESOLUTION", &set.shadows);
    put(!set.bloom, "FGO_BLOOM", "0");
    put(!set.depth_of_field, "FGO_DEPTH_OF_FIELD", "0");
    put(!set.motion_blur, "FGO_MOTION_BLUR", "0");
    put(set.taa, "FGO_TAA", "native");
    put(set.gpu == "nvidia", "FGO_VK_DEVICE", "NVIDIA");
    put(set.gpu == "amd", "FGO_VK_DEVICE", "AMD");
    put(set.gpu == "intel", "FGO_VK_DEVICE", "Intel");
    let fsr = clean(&layout.bin.join("../share/fsr1"));
    put(fsr.join("ffx_fsr1.h").is_file() && std::env::var_os("FGO_FSR1_DIR").is_none(), "FGO_FSR1_DIR", &slashes(&fsr));
    for (kind, name) in [(Kind::Dlss, "FGO_DLSS_RUNTIME_DIR"), (Kind::Fsr, "FGO_FFX_RUNTIME_DIR")] {
        if std::env::var_os(name).is_none()
            && let Some(dir) = upscalers::ready(cfg, kind)
        {
            put(true, name, &native(&slashes(&clean(&dir))));
        }
    }
    if cfg!(target_os = "linux") {
        put(true, "FGO_RENDER_MODE", if cfg.render_mode.is_empty() { "auto" } else { &cfg.render_mode });
        put(true, "FGO_RENDERER_FALLBACK", "0");
        put(true, "FGO_HOST_WINDOW", "sdl3");
        let work = Path::new(&at.image).parent().and_then(Path::parent).map(slashes).unwrap_or_default();
        put(true, "FGO_WORK_ROOT", &work);
    } else {
        put(!cfg.render_mode.is_empty(), "FGO_RENDER_MODE", &cfg.render_mode);
    }
    env
}

/// "YYYYMMDD-HHMMSS", UTC.
pub fn stamp(now: SystemTime) -> String {
    let s = now.duration_since(UNIX_EPOCH).unwrap_or_default().as_secs();
    let (y, m, d) = date((s / 86400) as i64);
    format!("{y:04}{m:02}{d:02}-{:02}{:02}{:02}", s / 3600 % 24, s / 60 % 60, s % 60)
}
/// Civil date of a day number since 1970-01-01.
pub fn date(days: i64) -> (i64, u32, u32) {
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z.rem_euclid(146_097);
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    (yoe + era * 400 + i64::from(month <= 2), month as u32, (doy - (153 * mp + 2) / 5 + 1) as u32)
}

/// The game has a fixed address. Windows places other things by chance, and seldom one is there already: then the runner ends at
/// once with this code, and a new start finds the place free.
const PLACE_TAKEN: i32 = 5;
const STARTS: u32 = 5;

pub struct Session {
    child: Child,
    command: Command,
    starts: u32,
    dir: PathBuf,
    sessions: PathBuf,
    started: Instant,
    stage: Stage,
    running_seen: bool,
    offset: u64,
    tail: Vec<u8>,
    ended: Option<Ended>,
}

impl Session {
    pub fn start(cfg: &Config, set: &Settings, layout: &Layout) -> Result<Self, StartError> {
        let at = check(cfg)?;
        let io_error = |e: io::Error| StartError::Io(e.to_string());
        fs::create_dir_all(&at.profiles).map_err(io_error)?;
        fs::create_dir_all(&at.shader_cache).map_err(io_error)?;
        fs::create_dir_all(&at.sessions).map_err(io_error)?;
        let base = format!("{}/portable-play-{}", at.sessions, stamp(SystemTime::now()));
        let mut dir = PathBuf::from(&base);
        let mut number = 2;
        /* create_dir refuses an existing one: a session never writes into another's directory */
        while let Err(e) = fs::create_dir(&dir) {
            if e.kind() != io::ErrorKind::AlreadyExists || number > 99 {
                return Err(io_error(e));
            }
            dir = format!("{base}-{number}").into();
            number += 1;
        }
        for part in ["state", "cache", "log"] {
            fs::create_dir(dir.join(part)).map_err(io_error)?;
        }
        let native = |p: &str| if cfg!(windows) { p.replace('/', "\\") } else { p.to_owned() };
        let mut command = Command::new(native(&at.runner));
        command.args(["portable", "vulkan", &native(&at.image), &native(&at.data), &native(&slashes(&dir))]);
        for name in CLEARED {
            command.env_remove(name);
        }
        command.envs(environment(cfg, set, layout, &at));
        command.stdin(Stdio::null());
        command.stdout(File::create(dir.join("stdout.txt")).map_err(io_error)?);
        command.stderr(File::create(dir.join("stderr.txt")).map_err(io_error)?);
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            const CREATE_NO_WINDOW: u32 = 0x0800_0000;
            command.creation_flags(CREATE_NO_WINDOW);
        }
        #[cfg(not(windows))]
        command.current_dir(&dir);
        let child = command.spawn().map_err(io_error)?;
        Ok(Self {
            child,
            command,
            starts: 1,
            dir,
            sessions: at.sessions.into(),
            started: Instant::now(),
            stage: Stage::Starting,
            running_seen: false,
            offset: 0,
            tail: Vec::new(),
            ended: None,
        })
    }

    pub fn dir(&self) -> &Path {
        &self.dir
    }
    pub fn stage(&self) -> Stage {
        self.stage
    }
    pub fn elapsed(&self) -> Duration {
        self.started.elapsed()
    }

    /// Never blocks. Some once the process is gone (the same result again afterwards).
    pub fn poll(&mut self) -> Option<&Ended> {
        if self.ended.is_none() {
            let exit = self.child.try_wait().ok().flatten();
            self.scan(); /* after the exit check, so the last lines are read */
            if let Some(status) = exit {
                if status.code() == Some(PLACE_TAKEN) && self.starts < STARTS
                    && let Ok(child) = self.command.spawn()
                {
                    self.child = child;
                    self.starts += 1;
                    return None;
                }
                let ended = conclude(&self.dir, status.code(), exit_signal(&status), self.running_seen);
                let _ = remember(&self.sessions, &ended);
                self.ended = Some(ended);
            }
        }
        self.ended.as_ref()
    }

    fn scan(&mut self) {
        let mut chunk = Vec::new();
        if let Ok(mut f) = File::open(self.dir.join("stderr.txt"))
            && f.seek(SeekFrom::Start(self.offset)).is_ok()
            && let Ok(n) = f.take(1 << 20).read_to_end(&mut chunk)
        {
            self.offset += n as u64;
        }
        self.tail.extend_from_slice(&chunk);
        let has = |needle: &str| self.tail.windows(needle.len()).any(|w| w == needle.as_bytes());
        let mut stage = self.stage;
        for (line, reached) in [
            ("stage=runtime-create", Stage::Graphics),
            ("stage=guest-enter", Stage::GameData),
            ("stage=loading-screen", Stage::HandedOver),
            ("stage=main-menu-ready", Stage::Ready),
        ] {
            if has(line) {
                stage = stage.max(reached);
            }
        }
        self.running_seen |= has("guest stream:");
        /* a line can be split between two reads */
        let keep = self.tail.len().saturating_sub(256);
        self.tail.drain(..keep);
        /* a runner without those lines has a window of its own by then */
        let waited = self.started.elapsed();
        if waited > Duration::from_secs(150) || (self.running_seen && waited > Duration::from_secs(90)) {
            stage = stage.max(Stage::HandedOver);
        }
        self.stage = stage;
    }
}

/// The end of a text file, lossy.
pub fn tail_of(path: &Path, limit: u64) -> String {
    let mut bytes = Vec::new();
    if let Ok(mut f) = File::open(path) {
        let size = f.metadata().map(|m| m.len()).unwrap_or(0);
        let _ = f.seek(SeekFrom::Start(size.saturating_sub(limit)));
        let _ = f.take(limit).read_to_end(&mut bytes);
    }
    String::from_utf8_lossy(&bytes).into_owned()
}

fn exit_signal(status: &std::process::ExitStatus) -> Option<i32> {
    #[cfg(unix)]
    {
        use std::os::unix::process::ExitStatusExt;
        status.signal()
    }
    #[cfg(not(unix))]
    {
        let _ = status;
        None
    }
}

fn conclude(dir: &Path, code: Option<i32>, signal: Option<i32>, running_seen: bool) -> Ended {
    let errors = tail_of(&dir.join("stderr.txt"), 65536);
    let report = fs::read(dir.join("state/whole-boot.json")).ok().and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok());
    let symbol = report.as_ref().and_then(|r| r.get("failureSymbol")).and_then(|v| v.as_str()).unwrap_or("");
    let last_lines = || {
        let lines: Vec<&str> = errors.lines().filter(|l| !l.trim().is_empty()).collect();
        lines[lines.len().saturating_sub(4)..].join("\n")
    };
    let signal_detail = || {
        let last = last_lines();
        match signal {
            Some(s) if last.is_empty() => format!("killed by signal {s}"),
            Some(s) => format!("killed by signal {s}\n{last}"),
            None => last,
        }
    };
    let (outcome, detail) = match (&report, code) {
        (_, Some(4)) if errors.contains("profile slot in use") => (Outcome::SlotInUse, last_lines()),
        (_, None) => (Outcome::Crashed, signal_detail()), /* ended by a signal */
        (None, _) => (if running_seen { Outcome::Crashed } else { Outcome::StartFailed }, last_lines()),
        (Some(_), _) if !symbol.is_empty() => (Outcome::Stopped, symbol.to_owned()),
        (Some(_), Some(0)) => (Outcome::Clean, String::new()),
        (Some(_), _) => (Outcome::ExitFault, last_lines()),
    };
    Ended { outcome, exit_code: code.or_else(|| signal.map(|s| 128 + s)).unwrap_or(-1), session: dir.to_owned(), detail }
}

/// `<sessions>/last-launch.txt`, the record the other launchers read and write too.
fn remember(sessions: &Path, e: &Ended) -> io::Result<()> {
    let detail = e.detail.replace(['\r', '\n'], "|");
    let text = format!(
        "outcome={}\nexit_code={}\nslot=\nsession={}\nsummary={:?}\ndetail={detail}\ngamepad=\nbackup=\n",
        e.outcome as u32, e.exit_code as u32, slashes(&e.session), e.outcome
    );
    replace_file(&sessions.join("last-launch.txt"), text.as_bytes())
}

pub fn last(cfg: &Config) -> Option<Ended> {
    let text = fs::read_to_string(Path::new(&cfg.sessions).join("last-launch.txt")).ok()?;
    let get = |key: &str| text.lines().find_map(|l| l.split_once('=').filter(|(k, _)| *k == key).map(|(_, v)| v));
    Some(Ended {
        outcome: Outcome::from_number(get("outcome")?.parse().ok()?)?,
        exit_code: get("exit_code")?.parse::<u32>().ok()? as i32,
        session: get("session")?.into(),
        detail: get("detail").unwrap_or("").replace('|', "\n"),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn shader_cache_falls_back_to_sessions_when_env_unset_or_empty() {
        let sessions = "/tmp/sessions/build/boot-p2";
        assert_eq!(shader_cache_dir(sessions, Some("/custom".into()), Some("/xdg".into()), Some("/home/user".into())), "/custom");
        assert_eq!(shader_cache_dir(sessions, Some(String::new()), Some("/xdg".into()), Some("/home/user".into())), "/xdg/fgo-arcade-portable/shaders");
        assert_eq!(shader_cache_dir(sessions, None, Some(String::new()), Some("/home/user".into())), "/home/user/.cache/fgo-arcade-portable/shaders");
        assert_eq!(shader_cache_dir(sessions, None, None, None), "/tmp/sessions/build/boot-p2/shader-cache");
        assert_eq!(shader_cache_dir(sessions, Some(String::new()), Some(String::new()), Some(String::new())), "/tmp/sessions/build/boot-p2/shader-cache");
    }

    #[test]
    fn vsync_and_gpu_match_settings_store_environment() {
        let cfg = Config::default_for(&Layout::new(Path::new("/tmp/pkg/bin"), None));
        let layout = Layout::new(Path::new("/tmp/pkg/bin"), None);
        let places = Places {
            runner: "/tmp/pkg/bin/runner".into(),
            image: "/tmp/game/App/ago.exe".into(),
            data: "/tmp/pkg/data".into(),
            sessions: "/tmp/sessions/build/boot-p2".into(),
            output: "/tmp/sessions".into(),
            profiles: "/tmp/profiles".into(),
            shader_cache: "/tmp/sessions/shader-cache".into(),
        };
        let get = |set: &Settings, name: &str| {
            environment(&cfg, set, &layout, &places).into_iter().filter(|(k, _)| *k == name).map(|(_, v)| v).collect::<Vec<_>>()
        };

        /* 60 Hz: vsync controls fifo */
        assert_eq!(get(&Settings { target_fps: 60, vsync: false, ..Default::default() }, "FGO_VK_PRESENT"), Vec::<String>::new());
        assert_eq!(get(&Settings { target_fps: 60, vsync: true, ..Default::default() }, "FGO_VK_PRESENT"), vec!["fifo"]);
        /* >60 Hz: mailbox always wins, matching runtime-rs settings_store.rs */
        assert_eq!(get(&Settings { target_fps: 120, vsync: false, ..Default::default() }, "FGO_VK_PRESENT"), vec!["mailbox"]);
        assert_eq!(get(&Settings { target_fps: 120, vsync: true, ..Default::default() }, "FGO_VK_PRESENT"), vec!["mailbox"]);
        /* GPU choices */
        assert_eq!(get(&Settings { gpu: "auto".into(), ..Default::default() }, "FGO_VK_DEVICE"), Vec::<String>::new());
        assert_eq!(get(&Settings { gpu: "nvidia".into(), ..Default::default() }, "FGO_VK_DEVICE"), vec!["NVIDIA"]);
        assert_eq!(get(&Settings { gpu: "amd".into(), ..Default::default() }, "FGO_VK_DEVICE"), vec!["AMD"]);
        assert_eq!(get(&Settings { gpu: "intel".into(), ..Default::default() }, "FGO_VK_DEVICE"), vec!["Intel"]);
    }

    #[test]
    fn conclude_records_unix_signal_cleanly() {
        let dir = std::env::temp_dir().join(format!("fgo-launch-signal-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("stderr.txt"), "fatal line\n").unwrap();

        let ended = conclude(&dir, None, Some(11), true);
        assert_eq!(ended.outcome, Outcome::Crashed);
        assert_eq!(ended.exit_code, 139);
        assert!(ended.detail.contains("killed by signal 11"), "{}", ended.detail);
        assert!(ended.detail.contains("fatal line"), "{}", ended.detail);

        let ended_no_sig = conclude(&dir, None, None, true);
        assert_eq!(ended_no_sig.outcome, Outcome::Crashed);
        assert_eq!(ended_no_sig.exit_code, -1);

        let _ = fs::remove_dir_all(&dir);
    }
}
