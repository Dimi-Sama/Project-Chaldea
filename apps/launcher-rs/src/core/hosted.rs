//! Under another launcher (RecompLauncher, Quiver): the player's copy is prepared and the game is played without our window.
//! They set `RECOMPLAUNCHER=1` and name in `RECOMPLAUNCHER_DATA` the one folder that everything is written to; what is printed
//! here is what they read.
use super::{
    config::{self, Config, Layout},
    english,
    game::{self, Problem, Status},
    launch::{Outcome, Session, StartError},
    settings::Settings,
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

/// Makes the game ready from the player's copy; `say` gets the lines to print. Without a copy: the one used before.
pub fn prepare(source: Option<&Path>, layout: &Layout, say: &(dyn Fn(String) + Sync)) -> bool {
    match try_prepare(source, layout, say) {
        Ok(built) => {
            fetch_upscalers(layout, say);
            say(format!("progress 1 {}", if built { "Ready" } else { "Already built" }));
            true
        }
        Err(p) => {
            say(refusal(&p));
            false
        }
    }
}
/// The upscaler files this computer can use, as a part of the setup the player asked for: the game's own menu can then offer
/// them. The game is ready without them, so a failure is only told.
fn fetch_upscalers(layout: &Layout, say: &(dyn Fn(String) + Sync)) {
    let Ok(cfg) = Config::load(layout) else { return };
    for kind in Kind::ALL.into_iter().filter(|k| upscalers::allowed() && k.useful() && upscalers::ready(&cfg, *k).is_none()) {
        say(format!("progress 0.980 Downloading {}", kind.name()));
        if let Err(e) = kind.official().download(&cfg, &|_, _| {}) {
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

/// Plays, and waits for the end. The error is for the player.
pub fn play(layout: &Layout) -> Result<Outcome, String> {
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
            return Ok(ended.outcome);
        }
        std::thread::sleep(Duration::from_millis(200));
    }
}
