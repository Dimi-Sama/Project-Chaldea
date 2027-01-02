//! Player settings in `launcher-qt.ini`: the same keys, names and ranges as `src/runtime/overlay/settings_store.c`.
//! Upscaler, quality and vsync are applied by the runner itself from the file; the others also go into its environment
//! (see `launch::environment`).
use super::ini::Ini;
use std::{io, path::Path};

pub const RATES: &[u32] = &[60, 90, 120, 144, 180];
pub const SHADOWS: &[&str] = &["default", "1024", "2048", "4096"];
pub const UPSCALERS: &[&str] = &["off", "fsr1", "fsr2", "dlss", "fsr"];
pub const QUALITIES: &[&str] = &["follow", "native", "quality", "balanced", "performance", "ultra"];
pub const DISPLAYS: &[&str] = &["auto", "windowed", "fullscreen"];
pub const OVERLAYS: &[&str] = &["off", "compact", "advanced"];
pub const GPUS: &[&str] = &["auto", "nvidia", "amd", "intel"];

#[derive(Clone, Debug, PartialEq)]
pub struct Settings {
    pub volume: u32,
    pub sound: bool,
    pub target_fps: u32,
    pub shadows: String,
    pub bloom: bool,
    pub depth_of_field: bool,
    pub motion_blur: bool,
    pub taa: bool,
    pub gpu: String,
    pub upscaler: String,
    pub quality: String,
    pub vsync: bool,
    pub display: String,
    pub fps_overlay: String,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            volume: 100,
            sound: true,
            target_fps: 60,
            shadows: "default".into(),
            bloom: true,
            depth_of_field: true,
            motion_blur: true,
            taa: false,
            gpu: "auto".into(),
            upscaler: "off".into(),
            quality: "quality".into(),
            vsync: false,
            display: "auto".into(),
            fps_overlay: "off".into(),
        }
    }
}

impl Settings {
    pub fn load(path: &Path) -> io::Result<Self> {
        Ok(Self::from_ini(&Ini::read(path)?))
    }

    /// An absent or invalid value keeps its default, one by one.
    pub fn from_ini(ini: &Ini) -> Self {
        let mut s = Self::default();
        /* QSettings (the Qt launcher) may have quoted a value */
        let get = |section, key| ini.get(section, key).map(|v| v.trim_end().trim_matches('"'));
        let flag = |section, key, to: &mut bool| match get(section, key) {
            Some("true" | "1") => *to = true,
            Some("false" | "0") => *to = false,
            _ => {}
        };
        let pick = |section, key, allowed: &[&str], to: &mut String| {
            if let Some(v) = get(section, key).filter(|v| allowed.contains(v)) {
                *to = v.to_owned();
            }
        };
        let number = |section, key| get(section, key).and_then(|v| v.parse::<u32>().ok());
        if let Some(v) = number("audio", "volume").filter(|v| *v <= 100) {
            s.volume = v;
        }
        if let Some(v) = number("graphics", "targetFps").filter(|v| RATES.contains(v)) {
            s.target_fps = v;
        }
        flag("audio", "sound", &mut s.sound);
        flag("graphics", "bloom", &mut s.bloom);
        flag("graphics", "depthOfField", &mut s.depth_of_field);
        flag("graphics", "motionBlur", &mut s.motion_blur);
        flag("graphics", "vsync", &mut s.vsync);
        s.taa = get("graphics", "taa") == Some("native");
        pick("graphics", "shadowResolution", SHADOWS, &mut s.shadows);
        pick("graphics", "gpuDevice", GPUS, &mut s.gpu);
        pick("graphics", "upscaler", UPSCALERS, &mut s.upscaler);
        pick("graphics", "upscalerQuality", QUALITIES, &mut s.quality);
        pick("ingame", "displayMode", DISPLAYS, &mut s.display);
        pick("ingame", "fpsOverlay", OVERLAYS, &mut s.fps_overlay);
        s
    }

    fn pairs(&self) -> [(&'static str, &'static str, String); 14] {
        let b = |v: bool| if v { "true" } else { "false" }.to_owned();
        [
            ("audio", "volume", self.volume.to_string()),
            ("audio", "sound", b(self.sound)),
            ("graphics", "targetFps", self.target_fps.to_string()),
            ("graphics", "shadowResolution", self.shadows.clone()),
            ("graphics", "bloom", b(self.bloom)),
            ("graphics", "depthOfField", b(self.depth_of_field)),
            ("graphics", "motionBlur", b(self.motion_blur)),
            ("graphics", "taa", if self.taa { "native" } else { "off" }.into()),
            ("graphics", "gpuDevice", self.gpu.clone()),
            ("graphics", "upscaler", self.upscaler.clone()),
            ("graphics", "upscalerQuality", self.quality.clone()),
            ("graphics", "vsync", b(self.vsync)),
            ("ingame", "displayMode", self.display.clone()),
            ("ingame", "fpsOverlay", self.fps_overlay.clone()),
        ]
    }

    /// Re-reads the file and replaces only what differs from `before`, so a value changed in the game meanwhile stays.
    pub fn save(&self, before: &Self, path: &Path) -> io::Result<()> {
        let mut ini = Ini::read(path)?;
        let mut changed = false;
        for ((section, key, value), (.., old)) in self.pairs().into_iter().zip(before.pairs()) {
            if value != old {
                ini.set(section, key, &value);
                changed = true;
            }
        }
        if changed { ini.write(path) } else { Ok(()) }
    }
}
