//! `launcher.cfg`: where things are, plus the few choices the game also edits (language, render mode).
//! Same file, same keys as the C launcher core (`apps/launcher/launcher_core.c`).
use super::{hosted, ini::Ini, update};
use std::{
    io,
    path::{Path, PathBuf},
};

pub const LANGUAGES: &[&str] = &["ja", "en"];
pub const UI_LANGUAGES: &[&str] = &["en", "fr"];
pub const RENDER_MODES: &[&str] = &["auto", "hdtv720", "wxga3", "hdtv1080", "wqhd", "uhd"];
pub const GAMEPADS: &[&str] = if cfg!(windows) { &["auto", "sdl3", "xinput", "none"] } else { &["auto", "sdl3", "none"] };
/// Every sessions directory ends with this: the runner derives its output root from it.
pub const SESSIONS_SUFFIX: &str = "/build/boot-p2";

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Config {
    pub runner: String,
    pub image: String,
    pub data: String,
    pub sessions: String,
    pub profiles: String,
    pub input_config: String,
    pub gamepad: String,
    pub language: String,
    /// Launcher interface language (`"en"` or `"fr"`; `""` treated as `"en"`).
    pub ui_language: String,
    pub render_mode: String,
    /// Which versions the launcher gets by itself (`update::CHANNELS`).
    pub updates: String,
}

/// Forward slashes everywhere, as the C core and the runner write them.
pub fn slashes(path: &Path) -> String {
    let text = path.to_string_lossy();
    let text = text.strip_prefix(r"\\?\").unwrap_or(&text);
    if cfg!(windows) { text.replace('\\', "/") } else { text.to_owned() }
}

/// Absolute path without "." and "..", without touching the disk.
pub fn clean(path: &Path) -> PathBuf {
    let path = std::path::absolute(path).unwrap_or_else(|_| path.to_owned());
    let mut out = PathBuf::new();
    for part in path.components() {
        match part {
            std::path::Component::ParentDir => {
                out.pop();
            }
            std::path::Component::CurDir => {}
            other => out.push(other),
        }
    }
    out
}

fn env_dir(name: &str) -> Option<PathBuf> {
    std::env::var_os(name).filter(|v| !v.is_empty()).map(PathBuf::from)
}
fn home() -> PathBuf {
    env_dir("HOME").unwrap_or_else(|| "/".into())
}

/// The package layout: <package>/bin holds this launcher and the runner; <package>/isolated holds what is written on
/// Windows, the XDG directories on Linux.
#[derive(Clone, Debug)]
pub struct Layout {
    pub bin: PathBuf,
    pub config: PathBuf,
}

impl Layout {
    pub fn new(bin: &Path, config: Option<&Path>) -> Self {
        let bin = clean(bin);
        let config = match config {
            Some(path) => clean(path),
            None if hosted::data().is_some() => clean(&hosted::data().unwrap_or_default().join("config/launcher.cfg")),
            None if cfg!(windows) => clean(&bin.join("../isolated/config/launcher.cfg")),
            None => env_dir("XDG_CONFIG_HOME").unwrap_or_else(|| home().join(".config")).join("fgo-arcade-portable/launcher.cfg"),
        };
        Self { bin, config }
    }
    /// The settings file the in-game menu edits. The name is historical (the Qt launcher created it).
    pub fn settings(&self) -> PathBuf {
        self.config.with_file_name("launcher-qt.ini")
    }
    pub fn runner(&self) -> PathBuf {
        let names: &[&str] = if cfg!(windows) { &["runtime-diagnostic-boot.exe", "fgo-arcade-portable.exe"] } else { &["fgo-arcade-portable"] };
        names.iter().map(|n| self.bin.join(n)).find(|p| p.is_file()).unwrap_or_else(|| self.bin.join(names[0]))
    }
}

impl Config {
    pub fn default_for(layout: &Layout) -> Self {
        let state = if let Some(data) = hosted::data() {
            clean(&data)
        } else if cfg!(windows) {
            clean(&layout.bin.join("../isolated"))
        } else {
            env_dir("FGO_OUTPUT_ROOT").unwrap_or_else(|| env_dir("XDG_STATE_HOME").unwrap_or_else(|| home().join(".local/state")).join("fgo-arcade-portable"))
        };
        let output = if cfg!(windows) { state.join("sessions") } else { state.clone() };
        Self {
            runner: slashes(&layout.runner()),
            image: beside(layout).map(|p| slashes(&p)).unwrap_or_default(),
            data: slashes(&clean(&layout.bin.join("../data"))),
            sessions: slashes(&output) + SESSIONS_SUFFIX,
            profiles: slashes(&state.join("profiles")),
            input_config: String::new(),
            gamepad: "auto".into(),
            language: "ja".into(),
            ui_language: String::new(),
            render_mode: String::new(),
            updates: "stable".into(),
        }
    }

    /// Defaults, then the file. The runner and data beside this launcher win over saved paths, so a moved package works.
    pub fn load(layout: &Layout) -> io::Result<Self> {
        let ini = Ini::read(&layout.config)?;
        let mut cfg = Self::default_for(layout);
        let text = |key: &str, to: &mut String| {
            if let Some(v) = ini.get("", key) {
                *to = v.to_owned();
            }
        };
        text("image", &mut cfg.image);
        text("sessions", &mut cfg.sessions);
        text("profiles", &mut cfg.profiles);
        text("input_config", &mut cfg.input_config);
        if !Path::new(&cfg.runner).is_file() {
            text("runner", &mut cfg.runner);
        }
        if !Path::new(&cfg.data).is_dir() {
            text("data", &mut cfg.data);
        }
        let choice = |key: &str, allowed: &[&str], to: &mut String| {
            if let Some(v) = ini.get("", key).filter(|v| allowed.contains(v)) {
                *to = v.to_owned();
            }
        };
        choice("gamepad", GAMEPADS, &mut cfg.gamepad);
        choice("language", LANGUAGES, &mut cfg.language);
        choice("ui_language", UI_LANGUAGES, &mut cfg.ui_language);
        choice("render_mode", RENDER_MODES, &mut cfg.render_mode);
        choice("updates", update::CHANNELS, &mut cfg.updates);
        if !Path::new(&cfg.image).is_file()
            && let Some(found) = beside(layout)
        {
            cfg.image = slashes(&found);
        }
        Ok(cfg)
    }

    /// Re-reads the file and replaces only what differs from `before`; keys of the older launchers are kept.
    pub fn save(&self, before: Option<&Self>, layout: &Layout) -> io::Result<()> {
        let mut ini = Ini::read(&layout.config)?;
        let fresh = ini == Ini::default();
        let old = before.map(Self::pairs);
        for (i, (key, value)) in self.pairs().into_iter().enumerate() {
            if value.chars().any(char::is_control) {
                return Err(io::Error::new(io::ErrorKind::InvalidInput, format!("{key}: control character")));
            }
            if fresh || old.as_ref().is_none_or(|o| o[i].1 != value) {
                ini.set("", key, value);
            }
        }
        /* read by the older launchers and by the in-game menu's restart */
        if ini.get("", "renderer") != Some("vulkan") {
            ini.set("", "renderer", "vulkan");
        }
        ini.write(&layout.config)
    }

    fn pairs(&self) -> [(&'static str, &str); 11] {
        [
            ("runner", &self.runner),
            ("image", &self.image),
            ("data", &self.data),
            ("sessions", &self.sessions),
            ("profiles", &self.profiles),
            ("input_config", &self.input_config),
            ("gamepad", &self.gamepad),
            ("language", &self.language),
            ("ui_language", &self.ui_language),
            ("render_mode", &self.render_mode),
            ("updates", &self.updates),
        ]
    }

    pub fn game_found(&self) -> bool {
        Path::new(&self.image).is_file()
    }
}

/// A copy of the game extracted beside the package.
fn beside(layout: &Layout) -> Option<PathBuf> {
    ["../App/ago.exe", "../../App/ago.exe"].iter().map(|r| clean(&layout.bin.join(r))).find(|p| p.is_file())
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ImageProblem {
    NotFound,
    Unreadable,
    NotTheGame,
}

/// The shallowest `App/ago.exe` (or, failing that, `ago.exe`) at most four folders down.
fn search(root: &Path) -> Option<PathBuf> {
    let (mut level, mut second) = (vec![root.to_owned()], None);
    for _ in 0..5 {
        let mut next = Vec::new();
        for dir in &level {
            for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
                let kind = e.file_type();
                if kind.as_ref().is_ok_and(|k| k.is_dir()) {
                    next.push(e.path());
                } else if e.file_name().eq_ignore_ascii_case("ago.exe") {
                    if dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case("app")) {
                        return Some(e.path());
                    }
                    second.get_or_insert(e.path());
                }
            }
        }
        level = next;
    }
    second
}

/// `ago.exe` of an installation given as the file itself, its App folder or any folder above. Only read.
pub fn find_image(path: &Path) -> Result<PathBuf, ImageProblem> {
    let is_image = |p: &Path| p.is_file() && p.file_name().is_some_and(|n| n.eq_ignore_ascii_case("ago.exe"));
    let image = if is_image(path) {
        path.to_owned()
    } else {
        ["ago.exe", "App/ago.exe", "app/ago.exe"].iter().map(|r| path.join(r)).find(|p| is_image(p)).or_else(|| search(path)).ok_or(ImageProblem::NotFound)?
    };
    let mut head = [0u8; 2];
    let size = std::fs::File::open(&image)
        .and_then(|mut f| {
            io::Read::read_exact(&mut f, &mut head)?;
            f.metadata()
        })
        .map_err(|_| ImageProblem::Unreadable)?
        .len();
    if &head != b"MZ" || size < 1024 * 1024 { Err(ImageProblem::NotTheGame) } else { Ok(clean(&image)) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ui_language_round_trips_and_rejects_invalid_values() {
        let root = std::env::temp_dir().join(format!("fgo-cfg-uilang-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let layout = Layout::new(&root.join("bin"), Some(&root.join("isolated/config/launcher.cfg")));
        std::fs::create_dir_all(layout.config.parent().unwrap()).unwrap();

        let base = Config::default_for(&layout);
        assert_eq!(base.ui_language, "");

        let fr = Config { ui_language: "fr".into(), ..base.clone() };
        fr.save(Some(&base), &layout).unwrap();
        assert_eq!(Config::load(&layout).unwrap().ui_language, "fr");

        let en = Config { ui_language: "en".into(), ..fr.clone() };
        en.save(Some(&fr), &layout).unwrap();
        assert_eq!(Config::load(&layout).unwrap().ui_language, "en");

        std::fs::write(&layout.config, "ui_language=de\n").unwrap();
        assert_eq!(Config::load(&layout).unwrap().ui_language, "");

        let _ = std::fs::remove_dir_all(&root);
    }
}
