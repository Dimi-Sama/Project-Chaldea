//! Under another launcher (RecompLauncher, Quiver): the player's copy is prepared and the game is played without our window.
//! They set `RECOMPLAUNCHER=1` and name in `RECOMPLAUNCHER_DATA` the one folder that everything is written to; what is printed
//! here is what they read.
use super::{
    config::{self, Config, Layout},
    english,
    game::{self, Problem, Status},
    launch::{self, Ended, Outcome, Session, StartError},
    settings::Settings,
    update,
    upscalers::{self, Kind},
};
use std::{
    cell::RefCell,
    fs,
    path::{Path, PathBuf},
    sync::{
        Mutex,
        atomic::{AtomicU32, Ordering::Relaxed},
    },
    time::Duration,
};

/// Another launcher runs this one: nothing is updated or downloaded without being asked.
pub fn hosted() -> bool {
    std::env::var_os("RECOMPLAUNCHER").is_some_and(|v| v == "1")
}
/// Where everything that is written goes, when the other launcher says so.
pub fn data() -> Option<PathBuf> {
    std::env::var_os("RECOMPLAUNCHER_DATA").map(PathBuf::from).filter(|p| p.is_absolute())
}
/// Tells the other launcher that the game is made: there only when a preparation has finished.
pub fn mark(cfg: &Config) -> PathBuf {
    game::state(cfg).join("game-code/ready")
}

/// How far the preparation is, from 0 to 1, and what it does.
pub fn progress(s: &Status) -> Option<(f64, String)> {
    let part = |done: f64, all: f64| if all > 0.0 { (done / all).clamp(0.0, 1.0) } else { 0.0 };
    Some(match s {
        Status::Unpacking(done, all) => (0.2 * part(*done as f64, *all as f64), format!("Unpacking your copy, {} of {} MB", done >> 20, all >> 20)),
        Status::Checking => (0.2, "Checking your copy".into()),
        Status::Compiling(done, all) => (0.2 + 0.75 * part(*done as f64, *all as f64), format!("Building the game, part {done} of {all}")),
        Status::Linking => (0.96, "Finishing the game".into()),
        Status::Ready => (1.0, "Ready".into()),
        Status::Idle | Status::Failed(_) => return None,
    })
}
/// The last line for a player whose copy could not be prepared.
pub fn refusal(p: &Problem) -> String {
    let wrong = |why: &str| format!("wrong-input game {why}");
    match p {
        Problem::NoGame => wrong("No ago.exe in there. Choose the FGO Arcade folder, the one that contains App, or its zip, rar or 7z."),
        Problem::OtherBuild => wrong("This is not game version 11.51, the only one supported."),
        Problem::Modified => wrong("This ago.exe has been modified. The original of version 11.51 is needed."),
        Problem::Password => wrong("This archive has a password. Unpack it yourself, then choose the folder."),
        Problem::Space { need, free } => format!("Not enough disk space: {} GB are needed, {} GB are free.", need.div_ceil(1 << 30), free >> 30),
        Problem::Cancelled => "The preparation was cancelled.".into(),
        Problem::Other(why) => format!("The preparation failed: {}", why.chars().map(|c| if c.is_control() { ' ' } else { c }).take(300).collect::<String>()),
    }
}

/// What the player ticked besides the game itself.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Extras {
    pub english: bool,
    pub fsr: bool,
    /// Only with NVIDIA's licence accepted by the player: that is what their tick says.
    pub dlss: bool,
}
impl Extras {
    pub fn read(args: &[String]) -> Result<Self, String> {
        let has = |name: &str| args.iter().any(|a| a == name);
        if has("--with-dlss") && !has("--accept-nvidia-license") {
            return Err("DLSS needs NVIDIA's licence to be accepted first (--accept-nvidia-license).".into());
        }
        Ok(Self { english: has("--with-english"), fsr: has("--with-fsr"), dlss: has("--with-dlss") })
    }
}

/// Makes the game ready from the player's copy; `say` gets the lines to print. Without a copy: the one used before.
pub fn prepare(source: Option<&Path>, extras: Extras, layout: &Layout, say: &(dyn Fn(String) + Sync)) -> bool {
    let first = !layout.config.is_file();
    match try_prepare(source, layout, say) {
        Ok(built) => {
            if let Ok(cfg) = Config::load(layout) {
                fetch_english(extras, first, &cfg, layout, say);
                fetch_upscalers(extras, &cfg, say);
            }
            say(format!("progress 1 {}", if built { "Ready" } else { "Already built" }));
            true
        }
        Err(p) => {
            say(refusal(&p));
            false
        }
    }
}
/// The English texts. The first time (they may be in the player's copy already) the game is set to English; later the player's own choice stays.
fn fetch_english(extras: Extras, first: bool, cfg: &Config, layout: &Layout, say: &(dyn Fn(String) + Sync)) {
    if !extras.english {
        return;
    }
    let new = first || !english::available(cfg);
    let last = AtomicU32::new(0);
    let tell = |s: english::Status| {
        if let english::Status::Downloading(_, have, all) = s {
            let part = (have * 100 / all.max(1)) as u32;
            if last.swap(part, Relaxed) != part {
                say(format!("progress {:.3} Downloading the English texts, {part} %", 0.97 + 0.0001 * f64::from(part)));
            }
        }
    };
    let done = english::update(cfg, &english::Source::default(), false, &tell);
    let saved = if new && english::available(cfg) { Config { language: "en".into(), ..cfg.clone() }.save(Some(cfg), layout) } else { Ok(()) };
    if let Err(e) = done.map(|_| ()).and(saved) {
        say(format!("The English texts could not be downloaded, the game works without them: {e}"));
    }
}
/// The upscaler files the player ticked. The game is ready without them, so a failure is only told.
fn fetch_upscalers(extras: Extras, cfg: &Config, say: &(dyn Fn(String) + Sync)) {
    let wanted = |k: Kind| if k == Kind::Dlss { extras.dlss } else { extras.fsr };
    for kind in Kind::ALL.into_iter().filter(|k| wanted(*k) && upscalers::allowed() && k.useful() && upscalers::ready(cfg, *k).is_none()) {
        say(format!("progress 0.985 Downloading {}", kind.name()));
        if let Err(e) = kind.official().download(cfg, &|_, _| {}) {
            say(format!("{} could not be downloaded, the game works without it: {e}", kind.name()));
        }
    }
}
fn try_prepare(source: Option<&Path>, layout: &Layout, say: &(dyn Fn(String) + Sync)) -> Result<bool, Problem> {
    let cfg = Config::load(layout)?;
    let source = config::clean(source.unwrap_or(Path::new(&cfg.image)));
    let archive = game::is_archive(&source);
    let image = if archive { None } else { Some(config::find_image(&source).map_err(|_| Problem::NoGame)?) };
    let ready = game::prepared(&cfg, layout);
    if archive && !source.is_file() {
        return Err(Problem::NoGame);
    }
    let mark = mark(&cfg);
    if !ready || archive {
        let _ = fs::remove_file(&mark);
    }
    let (found, told, last) = (RefCell::new(None), AtomicU32::new(u32::MAX), Mutex::new(String::new()));
    let tell = |s: Status| {
        if let Some((part, text)) = progress(&s) {
            let at = (part * 1000.0) as u32;
            /* the parts of an archive are told far more often than anyone can read */
            if told.swap(at, Relaxed) != at || *last.lock().unwrap() != text {
                say(format!("progress {part:.3} {text}"));
                *last.lock().unwrap() = text;
            }
        }
    };
    game::prepare(image.as_deref().unwrap_or(&source), &cfg, layout, &tell, &|p| *found.borrow_mut() = Some(p.to_owned()), &Default::default())?;
    if let Some(image) = image.or(found.into_inner()) {
        Config { image: config::slashes(&image), ..cfg.clone() }.save(Some(&cfg), layout)?;
    }
    fs::create_dir_all(mark.parent().unwrap_or(&mark))?;
    fs::write(&mark, fgo_recomp::compile::build_id().as_bytes())?;
    Ok(!ready || archive)
}

const MAX_STDERR_LINES: usize = 20;
const MAX_STDERR_BYTES: usize = 4096;
const MAX_REPORT_LINES: usize = 40;
const MAX_REPORT_BYTES: usize = 6144;

fn env_homes() -> Vec<String> {
    ["HOME", "USERPROFILE"].into_iter().filter_map(|n| std::env::var(n).ok()).filter(|v| !v.is_empty()).collect()
}

fn os_label() -> String {
    let mut os = format!("{}/{}", std::env::consts::OS, std::env::consts::ARCH);
    if cfg!(target_os = "linux")
        && fs::read_to_string("/etc/os-release").is_ok_and(|t| t.to_ascii_lowercase().contains("steamos"))
    {
        os.push_str(" (SteamOS)");
    }
    os
}

fn latest_session_dir(sessions: &Path) -> Option<PathBuf> {
    let mut dirs: Vec<_> = fs::read_dir(sessions)
        .ok()?
        .filter_map(|e| e.ok())
        .filter_map(|e| {
            let p = e.path();
            let name = e.file_name().into_string().ok()?;
            (p.is_dir() && name.starts_with("portable-play-")).then_some((name, p))
        })
        .collect();
    dirs.sort_by(|a, b| a.0.cmp(&b.0));
    dirs.pop().map(|(_, p)| p)
}

fn diagnostic_highlights(raw: &str, homes: &[&str]) -> Vec<String> {
    let mut out = Vec::new();
    let mut last_startup: Option<String> = None;
    let mut stack_lines = 0usize;
    for line in raw.lines() {
        let clean: String = line.trim_end_matches('\r').chars().map(|c| if c.is_control() { ' ' } else { c }).collect();
        let trimmed = clean.trim();
        if trimmed.is_empty() {
            continue;
        }
        if trimmed.contains("portable.startup") {
            last_startup = Some(redact_home_with(trimmed, homes));
            continue;
        }
        let is_stack = trimmed.starts_with('#') && trimmed.chars().nth(1).is_some_and(|c| c.is_ascii_digit());
        if is_stack {
            if stack_lines < 20 {
                out.push(redact_home_with(&clean, homes));
                stack_lines += 1;
            }
            continue;
        }
        let wanted = [
            "Vulkan device",
            "Vulkan driver:",
            "Vulkan swapchain",
            "overlay/capture hook libraries",
            "host fault",
            "host exception",
        ];
        if wanted.iter().any(|needle| clean.contains(needle)) && out.len() < 40 {
            out.push(redact_home_with(trimmed, homes));
        }
    }
    if let Some(startup) = last_startup {
        out.push(startup);
    }
    out
}

/// Replaces occurrences of `homes` (and their `/` / `\` variants) with `~` so pasted reports do not expose usernames.
fn redact_home_with(text: &str, homes: &[&str]) -> String {
    let mut forms: Vec<String> = Vec::new();
    for h in homes {
        let trimmed = h.trim_end_matches(['/', '\\']);
        if trimmed.len() <= 3 {
            continue;
        }
        for variant in [trimmed.to_owned(), trimmed.replace('\\', "/"), trimmed.replace('/', "\\")] {
            if !forms.contains(&variant) {
                forms.push(variant);
            }
        }
    }
    forms.sort_by_key(|f| std::cmp::Reverse(f.len()));
    if forms.is_empty() {
        return text.to_owned();
    }
    let matches_at = |haystack: &str, needle: &str| -> Option<usize> {
        let bytes = haystack.as_bytes();
        let nbytes = needle.as_bytes();
        if bytes.len() < nbytes.len() {
            return None;
        }
        let prefix = &bytes[..nbytes.len()];
        let same = if cfg!(windows) { prefix.eq_ignore_ascii_case(nbytes) } else { prefix == nbytes };
        if !same {
            return None;
        }
        let after = haystack[nbytes.len()..].chars().next();
        let boundary = after.is_none_or(|c| matches!(c, '/' | '\\' | '"' | '\'' | ':' | ',' | ';' | ')' | ']' | '}') || c.is_whitespace());
        boundary.then_some(nbytes.len())
    };
    let mut out = String::with_capacity(text.len());
    let mut rest = text;
    while !rest.is_empty() {
        if let Some(len) = forms.iter().find_map(|f| matches_at(rest, f)) {
            out.push('~');
            rest = &rest[len..];
        } else {
            let ch = rest.chars().next().unwrap();
            out.push(ch);
            rest = &rest[ch.len_utf8()..];
        }
    }
    out
}

/// Replaces `HOME` and `USERPROFILE` paths in `text` with `~`.
pub fn redact_home(text: &str) -> String {
    let vars: Vec<String> = ["HOME", "USERPROFILE"].into_iter().filter_map(|n| std::env::var(n).ok()).filter(|v| !v.is_empty()).collect();
    let refs: Vec<&str> = vars.iter().map(String::as_str).collect();
    redact_home_with(text, &refs)
}

fn format_tail(text: &str, homes: &[&str]) -> String {
    format_tail_limited(text, homes, MAX_STDERR_LINES, MAX_STDERR_BYTES)
}

fn format_tail_limited(text: &str, homes: &[&str], max_lines: usize, max_bytes: usize) -> String {
    let lines: Vec<String> = text
        .lines()
        .map(|l| l.trim_end_matches('\r'))
        .filter(|l| !l.trim().is_empty())
        .map(|l| l.chars().map(|c| if c.is_control() { ' ' } else { c }).collect::<String>())
        .map(|l| redact_home_with(&l, homes))
        .collect();
    let recent = &lines[lines.len().saturating_sub(max_lines)..];
    let mut kept: Vec<&str> = Vec::new();
    let mut used = 0usize;
    for line in recent.iter().rev() {
        let sep = usize::from(!kept.is_empty());
        if used + sep + line.len() > max_bytes {
            if kept.is_empty() {
                let budget = max_bytes.saturating_sub(3);
                let mut start = line.len().saturating_sub(budget);
                while !line.is_char_boundary(start) {
                    start += 1;
                }
                return format!("...{}", &line[start..]);
            }
            break;
        }
        used += sep + line.len();
        kept.push(line);
    }
    kept.reverse();
    kept.join("\n")
}

/// The message printed by `--play` when the game ended with a problem, safe to paste publicly.
pub fn failure_report(end: &Ended) -> String {
    let vars = env_homes();
    let refs: Vec<&str> = vars.iter().map(String::as_str).collect();
    failure_report_with(end, &refs)
}

fn failure_report_with(end: &Ended, homes: &[&str]) -> String {
    let what = match end.outcome {
        Outcome::Clean => "The game ended normally.",
        Outcome::ExitFault => "The game closed unexpectedly without naming a failed step.",
        Outcome::Stopped => "The game stopped at a problem it reported.",
        Outcome::StartFailed => "The game failed to start.",
        Outcome::Crashed => "The game crashed.",
        Outcome::SlotInUse => "This Master slot is already open in another window.",
    };
    let ver = update::VERSION.unwrap_or("dev");
    let mut out = format!(
        "{what} (version {ver}, {}, exit code {})\nSession folder: {}",
        os_label(),
        end.exit_code,
        redact_home_with(&config::slashes(&end.session), homes)
    );
    if end.outcome == Outcome::Stopped && !end.detail.is_empty() {
        out.push_str(&format!("\nFailed step: {}", redact_home_with(&end.detail, homes)));
    }
    let raw = launch::tail_of(&end.session.join("stderr.txt"), 65536);
    let mut tail = format_tail(&raw, homes);
    if tail.is_empty() && end.outcome != Outcome::Stopped && !end.detail.is_empty() {
        tail = format_tail(&end.detail, homes);
    }
    if !tail.is_empty() {
        out.push_str("\nLast lines of stderr.txt:\n");
        out.push_str(&tail);
    }
    out
}

/// Builds a redacted, paste-ready bug report from the current settings and latest session.
pub fn bug_report(cfg: &Config, set: &Settings, last: Option<&Ended>) -> String {
    let vars = env_homes();
    let refs: Vec<&str> = vars.iter().map(String::as_str).collect();
    bug_report_with(cfg, set, last, &refs)
}

fn bug_report_with(cfg: &Config, set: &Settings, last: Option<&Ended>, homes: &[&str]) -> String {
    let ver = update::VERSION.unwrap_or("dev");
    let mut out = format!("Project Chaldea bug report\nVersion: {ver}\nSystem: {}", os_label());
    if hosted() {
        out.push_str("\nLauncher: RecompLauncher");
    }
    let res = if cfg.render_mode.is_empty() { "auto" } else { cfg.render_mode.as_str() };
    let lang = if cfg.language.is_empty() { "ja" } else { cfg.language.as_str() };
    let pad = if cfg.gamepad.is_empty() { "auto" } else { cfg.gamepad.as_str() };
    out.push_str(&format!(
        "\nSettings: res={res} upscaler={} quality={} fps={} vsync={} display={} gpu={} lang={lang} gamepad={pad} sound={} vol={}",
        set.upscaler, set.quality, set.target_fps, set.vsync, set.display, set.gpu, set.sound, set.volume
    ));
    let saved_last = if last.is_none() { launch::last(cfg) } else { None };
    let ended = last.or(saved_last.as_ref());
    let session_dir = ended.map(|e| e.session.clone()).or_else(|| latest_session_dir(Path::new(&cfg.sessions)));
    if let Some(e) = ended {
        out.push_str(&format!("\nOutcome: {:?} (exit code {})", e.outcome, e.exit_code));
        if e.outcome == Outcome::Stopped && !e.detail.is_empty() {
            out.push_str(&format!("\nFailed step: {}", e.detail));
        }
    }
    if let Some(dir) = &session_dir {
        out.push_str(&format!("\nSession folder: {}", config::slashes(dir)));
        if let Some(boot) = fs::read(dir.join("state/whole-boot.json")).ok().and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok()) {
            let sym = boot.get("failureSymbol").and_then(|v| v.as_str()).unwrap_or("");
            let why = boot.get("failureReason").and_then(|v| v.as_str()).unwrap_or("");
            if !sym.is_empty() || !why.is_empty() {
                out.push_str(&format!("\nBoot report: symbol={sym} reason={why}"));
            }
        }
        let raw = launch::tail_of(&dir.join("stderr.txt"), 65536);
        let highlights = diagnostic_highlights(&raw, homes);
        if !highlights.is_empty() {
            out.push_str("\nHighlights:\n");
            out.push_str(&highlights.join("\n"));
        }
        let mut tail = format_tail_limited(&raw, homes, MAX_REPORT_LINES, MAX_REPORT_BYTES);
        if tail.is_empty() && let Some(e) = ended && !e.detail.is_empty() {
            tail = format_tail_limited(&e.detail, homes, MAX_REPORT_LINES, MAX_REPORT_BYTES);
        }
        if !tail.is_empty() {
            out.push_str("\nLast lines of stderr.txt:\n");
            out.push_str(&tail);
        } else {
            out.push_str("\n(stderr.txt not found or empty)");
        }
    } else {
        out.push_str("\nSession folder: (none found)");
    }
    redact_home_with(&out, homes)
}

/// Builds a redacted bug report and writes it to `<sessions>/bug-report.txt`.
pub fn save_bug_report(cfg: &Config, set: &Settings, last: Option<&Ended>) -> Result<(String, PathBuf), String> {
    let report = bug_report(cfg, set, last);
    let dir = Path::new(&cfg.sessions);
    fs::create_dir_all(dir).map_err(|e| format!("Could not create sessions folder: {e}"))?;
    let path = dir.join("bug-report.txt");
    fs::write(&path, &report).map_err(|e| format!("Could not write bug-report.txt: {e}"))?;
    Ok((report, path))
}

/// Plays, and waits for the end. The error is for the player.
pub fn play(layout: &Layout) -> Result<Ended, String> {
    let (cfg, set) = Config::load(layout).and_then(|c| Ok((c, Settings::load(&layout.settings())?))).map_err(|e| format!("The settings cannot be read: {e}"))?;
    if !cfg.game_found() {
        return Err("The game is not there any more. Set it up again with your copy.".into());
    }
    if english::Build::of(Path::new(&cfg.image)) == english::Build::Other {
        return Err("This is not game version 11.51, the only one supported.".into());
    }
    if !game::prepared(&cfg, layout) {
        return Err("The game has to be prepared first. Set it up again.".into());
    }
    /* without the English pack the game plays in Japanese; nothing is downloaded here */
    let cfg = if cfg.language == "en" && !english::available(&cfg) { Config { language: "ja".into(), ..cfg } } else { cfg };
    let mut session = Session::start(&cfg, &set, layout).map_err(|e| match e {
        StartError::Missing(what, path) => format!("Missing file ({what}): {path}"),
        StartError::BadPath(what, path) => format!("This folder cannot be used ({what}): {path}"),
        StartError::Io(why) => format!("The game did not start: {why}"),
    })?;
    loop {
        if let Some(ended) = session.poll() {
            return Ok(ended.clone());
        }
        std::thread::sleep(Duration::from_millis(200));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn home_paths_are_redacted_and_tail_is_bounded() {
        assert_eq!(redact_home_with("/home/deck/games and /home/deck-other/other", &["/home/deck"]), "~/games and /home/deck-other/other");
        let win_in = r"failed at C:\Users\Public\fgo and C:/Users/Public/log";
        let win_out = redact_home_with(win_in, &[r"C:\Users\Public"]);
        assert_eq!(win_out, r"failed at ~\fgo and ~/log");
        let huge = (0..10).map(|i| format!("line-{i}: {}", "x".repeat(1000))).collect::<Vec<_>>().join("\n");
        let tail = format_tail(&huge, &[]);
        assert!(tail.len() <= MAX_STDERR_BYTES, "len={}", tail.len());
        assert!(tail.ends_with(&"x".repeat(1000)));
        assert!(!tail.contains("line-0:"));
        let one_huge = format!("start-{}", "y".repeat(6000));
        let single = format_tail(&one_huge, &[]);
        assert!(single.len() <= MAX_STDERR_BYTES && single.starts_with("..."));
    }

    #[test]
    fn bug_report_includes_highlights_redacts_home_and_writes_file() {
        let root = std::env::temp_dir().join(format!("fgo bug report {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let sessions = root.join("sessions");
        let sess = sessions.join("portable-play-20270102-120000");
        fs::create_dir_all(sess.join("state")).unwrap();
        let home = root.join("Users/TestUser");
        let home_str = home.to_string_lossy().into_owned();
        fs::write(
            sess.join("state/whole-boot.json"),
            r#"{"failureSymbol":"MSVCP140!write","failureReason":"access violation"}"#,
        )
        .unwrap();
        let mut lines = vec![
            format!("PC front end: Master slots in \"{home_str}/profiles\""),
            "[0] overlay/capture hook libraries in this process: graphics-hook64.dll".into(),
            "[0] Vulkan device 0: NVIDIA GeForce RTX 4070".into(),
            "[0] Vulkan driver: NVIDIA 621.47".into(),
            "[0] Vulkan swapchain 2560x1440, 3 images".into(),
            "portable.startup stage=runtime-start status=0 before_guest=1".into(),
            "portable.startup stage=guest-enter status=0 before_guest=1".into(),
            "host fault at ?+0x1234".into(),
            "  #0 ?+0x1234".into(),
            "  #1 MSVCP140.dll+0xb339".into(),
            "  host exception c0000005 reading 0x42".into(),
        ];
        for i in 0..50 {
            lines.push(format!("tail-{i:02}: path={home_str}/file-{i}"));
        }
        fs::write(sess.join("stderr.txt"), lines.join("\n")).unwrap();
        let cfg = Config { sessions: config::slashes(&sessions), render_mode: "wqhd".into(), language: "en".into(), ..Default::default() };
        let set = Settings::default();
        let ended = Ended { outcome: Outcome::Crashed, exit_code: -1, session: sess.clone(), detail: "boom".into() };
        let report = bug_report_with(&cfg, &set, Some(&ended), &[&home_str]);
        assert!(report.contains("Project Chaldea bug report"), "{report}");
        assert!(report.contains("Settings: res=wqhd"), "{report}");
        assert!(report.contains("Outcome: Crashed (exit code -1)"), "{report}");
        assert!(report.contains("Boot report: symbol=MSVCP140!write reason=access violation"), "{report}");
        assert!(report.contains("graphics-hook64.dll"), "{report}");
        assert!(report.contains("Vulkan driver: NVIDIA 621.47"), "{report}");
        assert!(report.contains("stage=guest-enter"), "{report}");
        assert!(!report.contains("stage=runtime-start"), "only last startup line expected:\n{report}");
        assert!(report.contains("host fault at ?+0x1234"), "{report}");
        assert!(report.contains("  #1 MSVCP140.dll+0xb339"), "{report}");
        assert!(report.contains("tail-49:"), "{report}");
        assert!(!report.contains("tail-00:"), "tail should be capped at 40 lines:\n{report}");
        assert!(!report.contains(&home_str), "home path leaked:\n{report}");
        assert!(!report.contains(&home_str.replace('\\', "/")), "home path (/) leaked:\n{report}");

        let (_, written) = save_bug_report(&cfg, &set, Some(&ended)).unwrap();
        assert_eq!(written, sessions.join("bug-report.txt"));
        assert!(written.is_file());
        let _ = fs::remove_dir_all(&root);
    }
}
