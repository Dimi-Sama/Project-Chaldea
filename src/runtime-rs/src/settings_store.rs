//! The player settings of the running game, kept in the launcher's own files (contract: `src/runtime/overlay/settings_store.h`):
//! a save replaces only the values that changed, and a start that fails with new graphics settings gets the old ones back.
use std::{
    ffi::OsString,
    fs, mem,
    ops::{Index, IndexMut},
    path::PathBuf,
};

const TEXT: usize = 16;
pub const NOW: u32 = 0;
pub const DISPLAY: u32 = 1;
pub const RESTART: u32 = 2;
pub const FSR1: u32 = 1;
pub const FSR2: u32 = 2;
pub const DLSS: u32 = 3;
pub const FSR_SDK: u32 = 4;

/* ---- files ---- */

/// A path as the C library takes it: on Windows in the system's code page, unless it is UTF-8 already.
fn local_path(path: &[u8]) -> Option<PathBuf> {
    #[cfg(unix)]
    return Some(std::os::unix::ffi::OsStringExt::from_vec(path.to_vec())).map(|p: OsString| p.into());
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStringExt;
        #[link(name = "kernel32")]
        unsafe extern "system" {
            fn MultiByteToWideChar(page: u32, flags: u32, text: *const u8, bytes: i32, out: *mut u16, room: i32) -> i32;
        }
        if let Ok(text) = str::from_utf8(path) {
            return Some(text.into());
        }
        let mut wide = vec![0; path.len()];
        // SAFETY: the active code page (0), with the true sizes of both buffers; no character takes more units than bytes.
        let n = unsafe { MultiByteToWideChar(0, 0, path.as_ptr(), i32::try_from(path.len()).ok()?, wide.as_mut_ptr(), wide.len() as i32) };
        (n > 0).then(|| OsString::from_wide(&wide[..n as usize]).into())
    }
}

fn skip_space(t: &[u8]) -> &[u8] {
    &t[t.iter().position(|c| !matches!(c, b' ' | b'\t')).unwrap_or(t.len())..]
}
/// The name in "[name]".
fn section_of(line: &[u8]) -> Option<&[u8]> {
    let rest = skip_space(line).strip_prefix(b"[")?;
    rest.iter().position(|&c| c == b']').map(|end| &rest[..end])
}
/// The value of a "key = value" line of this key.
fn value_of<'a>(line: &'a [u8], key: &[u8]) -> Option<&'a [u8]> {
    let line = skip_space(line);
    if matches!(line.first(), Some(b';' | b'#' | b'[')) {
        return None;
    }
    skip_space(line.strip_prefix(key)?).strip_prefix(b"=").map(skip_space)
}
/// An INI document: lines kept as they are, each with a NUL (which C callers rely on). Section "" is what precedes the first header.
#[derive(Default)]
pub struct Ini(Vec<Vec<u8>>);
struct Place {
    line: Option<usize>,
    /// Where a new key of the section goes.
    insert: usize,
    section_exists: bool,
}
impl Ini {
    fn parse(text: &[u8]) -> Self {
        let text = text.strip_prefix(b"\xef\xbb\xbf").unwrap_or(text);
        let line = |l: &[u8]| {
            let l = l.strip_suffix(b"\n").unwrap_or(l);
            let l = l.strip_suffix(b"\r").unwrap_or(l);
            [l.split(|&c| c == 0).next().unwrap_or_default(), b"\0"].concat()
        };
        Self(text.split_inclusive(|&c| c == b'\n').map(line).collect())
    }
    /// A missing file is an empty document.
    fn read(path: &[u8]) -> Self {
        const LIMIT: usize = 1 << 22;
        let mut text = local_path(path).and_then(|p| fs::read(p).ok()).unwrap_or_default();
        text.truncate(LIMIT);
        Self::parse(&text)
    }
    fn lines(&self) -> impl Iterator<Item = &[u8]> {
        self.0.iter().map(|l| &l[..l.len() - 1])
    }
    fn place(&self, section: &[u8], key: &[u8]) -> Place {
        let top = section.is_empty();
        let mut p = Place { line: None, insert: 0, section_exists: top };
        let mut inside = top;
        for (i, line) in self.lines().enumerate() {
            if let Some(name) = section_of(line) {
                inside = name == section;
                if inside {
                    (p.section_exists, p.insert) = (true, i + 1);
                } else if top && p.insert == 0 {
                    p.insert = i;
                }
                continue;
            }
            if !inside {
                continue;
            }
            if !skip_space(line).is_empty() {
                p.insert = i + 1;
            }
            if p.line.is_none() && value_of(line, key).is_some() {
                p.line = Some(i);
            }
        }
        p
    }
    fn get(&self, section: &str, key: &str) -> Option<&[u8]> {
        self.get_bytes(section.as_bytes(), key.as_bytes())
    }
    fn get_bytes(&self, section: &[u8], key: &[u8]) -> Option<&[u8]> {
        let line = &self.0[self.place(section, key).line?];
        value_of(&line[..line.len() - 1], key)
    }
    fn set(&mut self, section: &str, key: &str, value: impl AsRef<[u8]>) {
        self.set_bytes(section.as_bytes(), key.as_bytes(), value.as_ref());
    }
    fn set_bytes(&mut self, section: &[u8], key: &[u8], value: &[u8]) {
        let text = [key, b"=", value, b"\0"].concat();
        let place = self.place(section, key);
        match place.line {
            Some(i) => self.0[i] = text,
            None if place.section_exists => self.0.insert(place.insert, text),
            None => {
                if self.lines().last().is_some_and(|l| !skip_space(l).is_empty()) {
                    self.0.push(vec![0]);
                }
                self.0.push([b"[", section, b"]\0"].concat());
                self.0.push(text);
            }
        }
    }
    fn remove(&mut self, section: &[u8], key: &[u8]) -> bool {
        let line = self.place(section, key).line;
        line.map(|i| self.0.remove(i)).is_some()
    }
    fn text(&self) -> Vec<u8> {
        self.lines().flat_map(|l| [l, b"\n"].concat()).collect()
    }
    /// The file is replaced in one step.
    fn write(&self, path: &[u8]) -> bool {
        let Some((to, from)) = local_path(path).zip(local_path(&[path, b".ingame-tmp"].concat())) else { return false };
        let done = fs::write(&from, self.text()).and_then(|()| crate::host::patiently(|| fs::rename(&from, &to))).is_ok();
        if !done {
            let _ = fs::remove_file(from);
        }
        done
    }
}

/* ---- the record ---- */

/// The numbers of `fgo_settings`, in its order.
#[derive(Clone, Copy, PartialEq, Debug)]
#[repr(usize)]
pub enum Key {
    Version,
    FpsOverlay,
    OverlayCorner,
    UiScale,
    SafeArea,
    Telemetry,
    MenuOnStart,
    DisplayMode,
    TouchEnabled,
    TouchHoldLt,
    TouchToggleBack,
    TouchSpeed,
    TouchDeadzone,
    RenderScale,
    DrsTargetFps,
    DrsMin,
    DrsMax,
    TargetFps,
    Taa,
    ShadowResolution,
    Bloom,
    DepthOfField,
    MotionBlur,
    Upscaler,
    FsrSharpness,
    UpscalerQuality,
    UpscalerSharpness,
    Vsync,
    Volume,
    Sound,
}
use Key::*;
const NUMBERS: usize = Sound as usize + 1;
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Text {
    RenderMode,
    Language,
}
/// `fgo_settings`.
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
pub struct Settings {
    numbers: [u32; NUMBERS],
    /// Render mode and language, each with a NUL.
    texts: [[u8; TEXT]; 2],
}
impl Index<Key> for Settings {
    type Output = u32;
    fn index(&self, key: Key) -> &u32 {
        &self.numbers[key as usize]
    }
}
impl IndexMut<Key> for Settings {
    fn index_mut(&mut self, key: Key) -> &mut u32 {
        &mut self.numbers[key as usize]
    }
}
impl Default for Settings {
    fn default() -> Self {
        let mut s = Self { numbers: [0; NUMBERS], texts: [[0; TEXT]; 2] };
        for (key, value) in [
            (Version, 1),
            (UiScale, 100),
            (Telemetry, 1),
            (MenuOnStart, 1),
            (TouchEnabled, 1),
            (TouchHoldLt, 1),
            (TouchToggleBack, 1),
            (TouchSpeed, 5),
            (TouchDeadzone, 20),
            (DrsMin, 60),
            (DrsMax, 100),
            (TargetFps, 60),
            (Bloom, 1),
            (DepthOfField, 1),
            (MotionBlur, 1),
            (FsrSharpness, 2),
            (UpscalerQuality, 2),
            (Volume, 100),
            (Sound, 1),
        ] {
            s[key] = value;
        }
        s
    }
}
#[derive(Clone, Copy)]
enum Kind {
    Number(Key, u32, u32),
    Flag(Key),
    /// Value i is the name i.
    Choice(Key, &'static [&'static str]),
    Text(Text),
}
struct Field {
    /// In launcher.cfg, not in the INI file.
    cfg: bool,
    section: &'static str,
    name: &'static str,
    kind: Kind,
    apply: u32,
}
const QUALITIES: &[&str] = &["follow", "native", "quality", "balanced", "performance", "ultra"];
/// One table for load, save, validation and how a change takes effect.
const FIELDS: [Field; 32] = {
    use Kind::*;
    const fn ini(section: &'static str, name: &'static str, kind: Kind, apply: u32) -> Field {
        Field { cfg: false, section, name, kind, apply }
    }
    const fn cfg(name: &'static str, kind: Kind) -> Field {
        Field { cfg: true, section: "", name, kind, apply: RESTART }
    }
    [
        ini("ingame", "settingsVersion", Number(Version, 1, 1), NOW),
        ini("ingame", "fpsOverlay", Choice(FpsOverlay, &["off", "compact", "advanced"]), NOW),
        ini("ingame", "overlayCorner", Choice(OverlayCorner, &["top-left", "top-right", "bottom-left", "bottom-right"]), NOW),
        ini("ingame", "uiScale", Number(UiScale, 75, 200), NOW),
        ini("ingame", "safeArea", Number(SafeArea, 0, 10), NOW),
        ini("ingame", "telemetry", Flag(Telemetry), NOW),
        ini("ingame", "menuOnStart", Flag(MenuOnStart), NOW),
        ini("ingame", "displayMode", Choice(DisplayMode, &["auto", "windowed", "fullscreen"]), DISPLAY),
        ini("ingame", "touchPointer", Flag(TouchEnabled), NOW),
        ini("ingame", "touchHoldLeftTrigger", Flag(TouchHoldLt), NOW),
        ini("ingame", "touchToggleBack", Flag(TouchToggleBack), NOW),
        ini("ingame", "touchSpeed", Number(TouchSpeed, 1, 10), NOW),
        ini("ingame", "touchDeadzone", Number(TouchDeadzone, 5, 40), NOW),
        ini("graphics", "renderScale", Choice(RenderScale, &["dynamic", "native", "quality", "balanced", "performance", "custom"]), NOW),
        ini("graphics", "drsTargetFps", Number(DrsTargetFps, 0, 180), NOW),
        ini("graphics", "drsMinScale", Number(DrsMin, 50, 100), NOW),
        ini("graphics", "drsMaxScale", Number(DrsMax, 50, 100), NOW),
        ini("graphics", "targetFps", Number(TargetFps, 60, 180), RESTART),
        ini("graphics", "taa", Choice(Taa, &["off", "native"]), RESTART),
        ini("graphics", "shadowResolution", Number(ShadowResolution, 0, 4096), RESTART),
        ini("graphics", "bloom", Flag(Bloom), RESTART),
        ini("graphics", "depthOfField", Flag(DepthOfField), RESTART),
        ini("graphics", "motionBlur", Flag(MotionBlur), RESTART),
        ini("graphics", "upscaler", Choice(Upscaler, &["off", "fsr1", "fsr2", "dlss", "fsr"]), RESTART),
        ini("graphics", "upscalerQuality", Choice(UpscalerQuality, QUALITIES), RESTART),
        ini("graphics", "upscalerSharpness", Number(UpscalerSharpness, 0, 10), RESTART),
        ini("graphics", "fsrSharpness", Number(FsrSharpness, 0, 20), RESTART),
        ini("graphics", "vsync", Flag(Vsync), RESTART),
        ini("audio", "volume", Number(Volume, 0, 100), NOW),
        ini("audio", "sound", Flag(Sound), RESTART),
        cfg("render_mode", Text(self::Text::RenderMode)),
        cfg("language", Text(self::Text::Language)),
    ]
};
/// The few numbers that allow only some of their range.
fn allowed(key: Key, value: u32) -> bool {
    match key {
        TargetFps => matches!(value, 60 | 90 | 120 | 144 | 180),
        ShadowResolution => matches!(value, 0 | 1024 | 2048 | 4096),
        _ => true,
    }
}
impl Field {
    /// The field's key in [ingame-fallback].
    fn fallback(&self) -> String {
        format!("{}.{}", if self.cfg { "cfg" } else { "ini" }, self.name)
    }
    fn same(&self, a: &Settings, b: &Settings) -> bool {
        match self.kind {
            Kind::Number(key, ..) | Kind::Flag(key) | Kind::Choice(key, _) => a[key] == b[key],
            Kind::Text(t) => a.text(t) == b.text(t),
        }
    }
    fn valid(&self, s: &Settings) -> bool {
        match self.kind {
            Kind::Number(key, low, high) => (low..=high).contains(&s[key]) && allowed(key, s[key]),
            Kind::Flag(key) => s[key] <= 1,
            Kind::Choice(key, names) => (s[key] as usize) < names.len(),
            Kind::Text(t) => s.texts[t as usize].contains(&0) && t.allows(s.text(t)),
        }
    }
    /// The stored text's value into `s`; None (and nothing changed) when it is not one.
    fn parse(&self, s: &mut Settings, raw: &[u8]) -> Option<()> {
        if raw.len() >= 64 {
            return None;
        }
        let mut t = raw;
        while let [rest @ .., b' ' | b'\t'] = t {
            t = rest;
        }
        /* the Qt launcher may quote values */
        if let [b'"', inner @ .., b'"'] = t {
            t = inner;
        }
        let (key, value) = match self.kind {
            Kind::Flag(key) => match t {
                b"true" | b"1" => (key, 1),
                b"false" | b"0" => (key, 0),
                _ => return None,
            },
            Kind::Choice(key, names) => (key, names.iter().position(|n| n.as_bytes() == t)? as u32),
            Kind::Number(ShadowResolution, ..) if t == b"default" => (ShadowResolution, 0),
            Kind::Number(key, low, high) => {
                let value = str::from_utf8(t.trim_ascii_start()).ok()?.parse().ok()?;
                (key, Some(value).filter(|v| (low..=high).contains(v) && allowed(key, *v))?)
            }
            Kind::Text(which) => {
                if t.len() >= TEXT || !which.allows(t) {
                    return None;
                }
                s.set_text(which, t);
                return Some(());
            }
        };
        s[key] = value;
        Some(())
    }
    fn format(&self, s: &Settings) -> Vec<u8> {
        match self.kind {
            Kind::Flag(key) => if s[key] != 0 { "true" } else { "false" }.into(),
            Kind::Choice(key, names) => names[s[key] as usize].into(),
            Kind::Number(ShadowResolution, ..) if s[ShadowResolution] == 0 => b"default".into(),
            Kind::Number(key, ..) => s[key].to_string().into(),
            Kind::Text(t) => s.text(t).to_vec(),
        }
    }
}
impl Text {
    fn allows(self, value: &[u8]) -> bool {
        match self {
            Self::RenderMode => matches!(value, b"" | b"auto" | b"hdtv720" | b"wxga3" | b"hdtv1080" | b"wqhd" | b"uhd"),
            Self::Language => matches!(value, b"" | b"ja" | b"en"),
        }
    }
}
/// How a change of this number takes effect.
pub fn apply_class(key: Key) -> u32 {
    let is = |f: &&Field| matches!(f.kind, Kind::Number(k, ..) | Kind::Flag(k) | Kind::Choice(k, _) if k == key);
    FIELDS.iter().find(is).map_or(NOW, |f| f.apply)
}

/// The two files; a path that was not given has no document.
struct Files<'a> {
    paths: [Option<&'a [u8]>; 2],
    documents: [Ini; 2],
    changed: [bool; 2],
}
impl<'a> Files<'a> {
    fn read(ini: Option<&'a [u8]>, cfg: Option<&'a [u8]>) -> Self {
        Self { paths: [ini, cfg], documents: [ini, cfg].map(|p| p.map(Ini::read).unwrap_or_default()), changed: [false; 2] }
    }
    fn of(&self, field: &Field) -> Option<&Ini> {
        self.paths[usize::from(field.cfg)].map(|_| &self.documents[usize::from(field.cfg)])
    }
    /// For a change of the field's file.
    fn change(&mut self, field: &Field) -> Option<&mut Ini> {
        let n = usize::from(field.cfg);
        self.paths[n]?;
        self.changed[n] = true;
        Some(&mut self.documents[n])
    }
    /// An empty text is the launcher's default: no key at all.
    fn put(&mut self, field: &Field, value: &[u8]) {
        let place = (field.section.as_bytes(), field.name.as_bytes());
        if matches!(field.kind, Kind::Text(_)) && value.is_empty() {
            if self.of(field).is_some_and(|d| d.get_bytes(place.0, place.1).is_some())
                && let Some(d) = self.change(field)
            {
                d.remove(place.0, place.1);
            }
        } else if let Some(d) = self.change(field) {
            d.set_bytes(place.0, place.1, value);
        }
    }
    fn save(&self) -> bool {
        /* both are tried */
        let write = |n: usize| !self.changed[n] || self.paths[n].is_none_or(|p| self.documents[n].write(p));
        write(0) & write(1)
    }
}
fn forget_trial(ini: &mut Ini) {
    for f in &FIELDS {
        ini.remove(b"ingame-fallback", f.fallback().as_bytes());
    }
    ini.set("ingame", "trialPending", "0");
    ini.set("ingame", "trialBoots", "0");
}
pub(crate) fn put_environment(name: &str, value: Option<&str>) {
    #[cfg(windows)]
    {
        /* the C library keeps its own copy, which the executor's getenv reads */
        unsafe extern "C" {
            fn _putenv_s(name: *const std::ffi::c_char, value: *const std::ffi::c_char) -> i32;
        }
        let c = |t: &str| std::ffi::CString::new(t).unwrap_or_default();
        // SAFETY: two C strings; the settings are applied by the game's main thread at start.
        unsafe { _putenv_s(c(name).as_ptr(), c(value.unwrap_or_default()).as_ptr()) };
    }
    // SAFETY: as above.
    unsafe {
        match value {
            Some(value) => std::env::set_var(name, value),
            None => std::env::remove_var(name),
        }
    }
}
/// What this session was given, unless it is empty.
fn environment(name: &str) -> Option<Vec<u8>> {
    std::env::var_os(name).map(OsString::into_encoded_bytes).filter(|v| !v.is_empty())
}
/// The whole number that a text begins with, as the C library reads one; 0 without one.
fn number(text: &[u8]) -> i64 {
    let text = text.trim_ascii_start();
    let negative = text.first() == Some(&b'-');
    let digits = text.strip_prefix(b"-").or(text.strip_prefix(b"+")).unwrap_or(text);
    let size = digits.iter().take_while(|c| c.is_ascii_digit()).fold(0, |n: i64, c| n.saturating_mul(10).saturating_add((c - b'0').into()));
    if negative { -size } else { size }
}
/// The same of a number with a fraction, in tenths, up to `most` of them.
fn tenths_of(text: &[u8], most: u32) -> u32 {
    let text = text.trim_ascii_start();
    let end = text.iter().take_while(|c| c.is_ascii_digit() || b"+-.eE".contains(c)).count();
    let value = (1..=end).rev().find_map(|n| str::from_utf8(&text[..n]).ok()?.parse::<f64>().ok()).unwrap_or(0.0);
    (value * 10.0).round().clamp(0.0, most.into()) as u32
}
fn tenths(value: u32) -> String {
    format!("{}.{}", value / 10, value % 10)
}

impl Settings {
    /// What a session really runs with: the files, then what the launcher or a script prepared in the environment.
    pub fn session(ini: Option<&[u8]>, cfg: Option<&[u8]>) -> (Self, u32) {
        let (mut s, invalid) = Self::load(ini, cfg);
        let is = |name: &str, values: &[&str]| environment(name).is_some_and(|v| values.iter().any(|w| w.as_bytes() == v));
        let whole = |name: &str| environment(name).map_or(0, |v| u32::try_from(number(&v)).unwrap_or(0));
        if let Some(scale) = environment("FGO_RENDER_SCALE") {
            s[RenderScale] = crate::drs_controller::parse(&scale).unwrap_or(0);
        }
        let fps = whole("FGO_DRS_TARGET_FPS");
        if (30..=180).contains(&fps) {
            s[DrsTargetFps] = fps;
        }
        let (low, high) = (whole("FGO_DRS_MIN_SCALE"), whole("FGO_DRS_MAX_SCALE"));
        if (50..=100).contains(&high) {
            s[DrsMax] = high;
        }
        if (50..=s[DrsMax]).contains(&low) {
            s[DrsMin] = low;
        }
        s[TargetFps] = Some(whole("FGO_HIGH_FPS")).filter(|hz| allowed(TargetFps, *hz)).unwrap_or(60);
        let taa = if environment("FGO_TAA").is_some() { "FGO_TAA" } else { "FGO_AA" };
        s[Taa] = is(taa, &["1", "native", "on", "true"]).into();
        s[ShadowResolution] = Some(whole("FGO_SHADOW_RESOLUTION")).filter(|size| allowed(ShadowResolution, *size)).unwrap_or(0);
        s[Bloom] = (!is("FGO_BLOOM", &["0"])).into();
        s[DepthOfField] = (!is("FGO_DEPTH_OF_FIELD", &["0"])).into();
        s[MotionBlur] = (!is("FGO_MOTION_BLUR", &["0"])).into();
        s[Sound] = (!is("FGO_AUDIO", &["off"])).into();
        s[Volume] = environment("FGO_AUDIO_VOLUME").map_or(100, |v| number(&v).clamp(0, 100) as u32);
        for (name, which) in [("FGO_RENDER_MODE", self::Text::RenderMode), ("FGO_LANGUAGE", self::Text::Language)] {
            if let Some(value) = environment(name).filter(|v| which.allows(v)) {
                s.set_text(which, &value);
            }
        }
        /* what the renderer was started with */
        s[Upscaler] = if is("FGO_VK_SCALER", &["fsr1"]) { FSR1 } else { 0 };
        if let Some(sharpness) = environment("FGO_VK_FSR_SHARPNESS") {
            s[FsrSharpness] = tenths_of(&sharpness, 20);
        }
        s[Vsync] = is("FGO_VK_PRESENT", &["fifo"]).into();
        for (name, upscaler) in [("fsr2", FSR2), ("dlss", DLSS), ("fsr", FSR_SDK)] {
            if is("FGO_VK_UPSCALER", &[name]) {
                s[Upscaler] = upscaler;
            }
        }
        let quality = environment("FGO_UPSCALER_QUALITY").and_then(|v| QUALITIES.iter().position(|q| q.as_bytes() == v));
        s[UpscalerQuality] = quality.unwrap_or(0) as u32;
        if let Some(sharpness) = environment("FGO_VK_UPSCALER_SHARPNESS") {
            s[UpscalerSharpness] = tenths_of(&sharpness, 10);
        }
        /* for a test: the counter without touching a file */
        if environment("FGO_FPS_OVERLAY").is_some() {
            s[FpsOverlay] = if is("FGO_FPS_OVERLAY", &["advanced"]) { 2 } else { is("FGO_FPS_OVERLAY", &["compact"]).into() };
        }
        (s, invalid)
    }
    /// Up to the NUL.
    pub fn text(&self, which: Text) -> &[u8] {
        self.texts[which as usize].split(|&c| c == 0).next().unwrap_or_default()
    }
    pub fn set_text(&mut self, which: Text, value: &[u8]) {
        let mut text = [0; TEXT];
        crate::blob::put_text(&mut text, value);
        self.texts[which as usize] = text;
    }
    pub fn valid(&self) -> bool {
        FIELDS.iter().all(|f| f.valid(self)) && self[DrsMin] <= self[DrsMax] && (self[DrsTargetFps] == 0 || self[DrsTargetFps] >= 30)
    }
    /// The files' values over the defaults, and how many were there but not valid.
    pub fn load(ini: Option<&[u8]>, cfg: Option<&[u8]>) -> (Self, u32) {
        let files = Files::read(ini, cfg);
        let (mut s, mut invalid) = (Self::default(), 0);
        for f in &FIELDS {
            if let Some(raw) = files.of(f).and_then(|d| d.get(f.section, f.name)) {
                invalid += u32::from(f.parse(&mut s, raw).is_none());
            }
        }
        (s, invalid)
    }
    pub fn restart_differs(&self, other: &Self) -> bool {
        FIELDS.iter().any(|f| f.apply == RESTART && !f.same(self, other))
    }
    /// Writes what differs from `before` (everything without it). Changes that need a restart become a trial, with the
    /// values they replaced.
    pub fn save(&self, before: Option<&Self>, ini: Option<&[u8]>, cfg: Option<&[u8]>) -> bool {
        if !self.valid() {
            return false;
        }
        let mut files = Files::read(ini, cfg);
        let trial = before.filter(|b| b.restart_differs(self) && ini.is_some());
        for f in &FIELDS {
            let version = matches!(f.kind, Kind::Number(Version, ..));
            if files.of(f).is_none() || (!version && before.is_some_and(|b| f.same(b, self))) {
                continue;
            }
            let value = f.format(self);
            files.put(f, &value);
            if let Some(before) = trial.filter(|_| f.apply == RESTART && !(matches!(f.kind, Kind::Text(_)) && value.is_empty())) {
                /* once per trial: a chain of saves keeps the last value that is known to have started */
                let (key, old) = (f.fallback(), f.format(before));
                if files.documents[0].get("ingame-fallback", &key).is_none() {
                    files.documents[0].set("ingame-fallback", &key, if old.is_empty() { b"-" } else { &old[..] });
                }
            }
        }
        if trial.is_some() {
            files.documents[0].set("ingame", "trialPending", "1");
            files.documents[0].set("ingame", "trialBoots", "0");
            files.changed[0] = true;
        }
        files.save()
    }
    /// What the runtime applies at its start. `keep_set`: a variable the launcher or a script set stays.
    pub fn environment(&self, keep_set: bool) {
        let upscaler = self[Upscaler];
        let only = |on: bool, value: String| on.then_some(value);
        for (name, value) in [
            ("FGO_VK_SCALER", only(upscaler == FSR1, "fsr1".into())),
            ("FGO_VK_FSR_SHARPNESS", only(upscaler == FSR1, tenths(self[FsrSharpness]))),
            /* with a high frame-rate target the runtime's own pacing needs the non-blocking present */
            ("FGO_VK_PRESENT", only(self[Vsync] != 0 && self[TargetFps] <= 60, "fifo".into())),
            (
                "FGO_VK_UPSCALER",
                only(
                    (FSR2..=FSR_SDK).contains(&upscaler),
                    ["fsr2", "dlss", "fsr"].get(upscaler.wrapping_sub(FSR2) as usize).copied().unwrap_or_default().into(),
                ),
            ),
            (
                "FGO_UPSCALER_QUALITY",
                only(upscaler >= FSR2 && self[UpscalerQuality] != 0, QUALITIES.get(self[UpscalerQuality] as usize).copied().unwrap_or_default().into()),
            ),
            ("FGO_VK_UPSCALER_SHARPNESS", only(matches!(upscaler, FSR2 | FSR_SDK) && self[UpscalerSharpness] != 0, tenths(self[UpscalerSharpness]))),
        ] {
            let set = std::env::var_os(name).is_some_and(|v| !v.is_empty());
            /* the frame-rate target owns the presentation when vsync does not */
            if (keep_set && (set || value.is_none())) || (value.is_none() && name == "FGO_VK_PRESENT") {
                continue;
            }
            put_environment(name, value.as_deref());
        }
    }
    /// The environment the launcher derives from the settings, for this run.
    fn whole_environment(&self) {
        let fast = self[TargetFps] > 60;
        let text = |which| str::from_utf8(self.text(which)).ok().filter(|t| !t.is_empty());
        put_environment("FGO_HIGH_FPS", fast.then(|| self[TargetFps].to_string()).as_deref());
        put_environment("FGO_VK_PRESENT", fast.then_some("mailbox"));
        self.environment(false);
        put_environment("FGO_TAA", (self[Taa] != 0).then_some("native"));
        put_environment("FGO_SHADOW_RESOLUTION", (self[ShadowResolution] != 0).then(|| self[ShadowResolution].to_string()).as_deref());
        put_environment("FGO_BLOOM", (self[Bloom] == 0).then_some("0"));
        put_environment("FGO_DEPTH_OF_FIELD", (self[DepthOfField] == 0).then_some("0"));
        put_environment("FGO_MOTION_BLUR", (self[MotionBlur] == 0).then_some("0"));
        put_environment("FGO_AUDIO", (self[Sound] == 0).then_some("off"));
        put_environment("FGO_RENDER_MODE", text(Text::RenderMode));
        put_environment("FGO_LANGUAGE", text(Text::Language));
    }
}
/// First at every start: a trial whose last start was never confirmed is undone, also for this process. What was done, for the player.
fn boot_guard(ini: &[u8], cfg: Option<&[u8]>) -> Option<String> {
    let mut files = Files::read(Some(ini), cfg);
    if files.documents[0].get("ingame", "trialPending") != Some(b"1") {
        return None;
    }
    if files.documents[0].get("ingame", "trialBoots") == Some(b"0") {
        files.documents[0].set("ingame", "trialBoots", "1");
        files.documents[0].write(ini);
        return None;
    }
    let mut restored = 0;
    for f in FIELDS.iter().filter(|f| f.apply == RESTART) {
        let Some(old) = files.documents[0].get("ingame-fallback", &f.fallback()).map(<[u8]>::to_vec) else { continue };
        if let Some(d) = files.change(f) {
            if old == b"-" {
                d.remove(f.section.as_bytes(), f.name.as_bytes());
            } else {
                d.set(f.section, f.name, old);
            }
            restored += 1;
        }
    }
    forget_trial(&mut files.documents[0]);
    files.changed[0] = true;
    files.save();
    Settings::load(Some(ini), cfg).0.whole_environment();
    Some(format!("The last start with new graphics settings did not finish: {restored} previous value{} restored", if restored == 1 { "" } else { "s" }))
}
/// The trial is accepted, or its start is not counted (a clean exit before that).
fn end_trial(path: &[u8], accepted: bool) {
    let mut ini = Ini::read(path);
    if ini.get("ingame", "trialPending") == Some(b"1") {
        if accepted {
            forget_trial(&mut ini);
        }
        ini.set("ingame", "trialBoots", "0");
        ini.write(path);
    }
}

pub mod ffi {
    use super::*;
    use std::{
        ffi::{CStr, c_char, c_int},
        ptr::{null, null_mut},
        slice,
    };

    /// # Safety
    /// `p` is null or a C string that lives for `'a`.
    pub unsafe fn bytes<'a>(p: *const c_char) -> Option<&'a [u8]> {
        // SAFETY: the caller's promise.
        (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_bytes())
    }
    /// # Safety
    /// Every function here: pointers are null where the header allows it, else valid; texts are C strings.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_default(out: *mut Settings) {
        // SAFETY: the caller's promise.
        unsafe { out.write(Settings::default()) };
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_load(out: *mut Settings, ini: *const c_char, cfg: *const c_char) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let (settings, invalid) = Settings::load(bytes(ini), bytes(cfg));
            out.write(settings);
            invalid
        }
    }
    /// # Safety
    /// See `fgo_settings_default`; no other thread changes the environment meanwhile.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_session(out: *mut Settings, ini: *const c_char, cfg: *const c_char) -> u32 {
        // SAFETY: the caller's promise.
        unsafe {
            let (settings, invalid) = Settings::session(bytes(ini), bytes(cfg));
            out.write(settings);
            invalid
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_save(before: *const Settings, after: *const Settings, ini: *const c_char, cfg: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { if after.as_ref().is_some_and(|s| s.save(before.as_ref(), bytes(ini), bytes(cfg))) { 0 } else { -1 } }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_valid(s: *const Settings) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { s.as_ref() }.is_some_and(Settings::valid).into()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_settings_apply_class(offset: usize) -> u32 {
        const TEXTS: usize = mem::offset_of!(Settings, texts);
        let number = |k: Key| k as usize * 4 == offset;
        let found = |f: &&Field| match f.kind {
            Kind::Number(k, ..) | Kind::Flag(k) | Kind::Choice(k, _) => number(k),
            Kind::Text(t) => TEXTS + t as usize * TEXT == offset,
        };
        FIELDS.iter().find(found).map_or(NOW, |f| f.apply)
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_restart_differs(a: *const Settings, b: *const Settings) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { (*a).restart_differs(&*b).into() }
    }
    /// # Safety
    /// See `fgo_settings_default`; no other thread reads the environment meanwhile.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_environment(s: *const Settings, keep_set: c_int) {
        // SAFETY: the caller's promise.
        if let Some(s) = unsafe { s.as_ref() } {
            s.environment(keep_set != 0);
        }
    }
    /// # Safety
    /// See `fgo_settings_environment`; `note` is null or writable for `room` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_boot_guard(ini: *const c_char, cfg: *const c_char, note: *mut u8, room: usize) -> c_int {
        // SAFETY: the caller's promise.
        unsafe {
            let done = bytes(ini).and_then(|ini| boot_guard(ini, bytes(cfg)));
            if !note.is_null() {
                crate::blob::put_text(slice::from_raw_parts_mut(note, room), done.as_deref().unwrap_or_default().as_bytes());
            }
            done.is_some().into()
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_confirm(ini: *const c_char) {
        // SAFETY: the caller's promise.
        if let Some(ini) = unsafe { bytes(ini) } {
            end_trial(ini, true);
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_settings_clean_exit(ini: *const c_char) {
        // SAFETY: the caller's promise.
        if let Some(ini) = unsafe { bytes(ini) } {
            end_trial(ini, false);
        }
    }

    fn give(ini: Ini) -> *mut Ini {
        Box::into_raw(Box::new(ini))
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_read(path: *const c_char) -> *mut Ini {
        // SAFETY: the caller's promise.
        give(unsafe { bytes(path) }.map(Ini::read).unwrap_or_default())
    }
    /// # Safety
    /// `text` holds `size` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_parse(text: *const u8, size: usize) -> *mut Ini {
        // SAFETY: the caller's promise.
        give(if size == 0 { Ini::default() } else { Ini::parse(unsafe { slice::from_raw_parts(text, size) }) })
    }
    /// # Safety
    /// `ini` is null or a document of this library, not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_free(ini: *mut Ini) {
        if !ini.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(ini) });
        }
    }
    /// The result lives until the document changes.
    ///
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_get(ini: *const Ini, section: *const c_char, key: *const c_char) -> *const c_char {
        // SAFETY: the caller's promise. A value reaches to the end of its line, which has a NUL.
        match unsafe { (ini.as_ref(), bytes(section), bytes(key)) } {
            (Some(ini), Some(section), Some(key)) => ini.get_bytes(section, key).map_or(null(), |v| v.as_ptr().cast()),
            _ => null(),
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_set(ini: *mut Ini, section: *const c_char, key: *const c_char, value: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        match unsafe { (ini.as_mut(), bytes(section), bytes(key), bytes(value)) } {
            (Some(ini), Some(section), Some(key), Some(value)) if !key.is_empty() => {
                ini.set_bytes(section, key, value);
                1
            }
            _ => 0,
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_remove(ini: *mut Ini, section: *const c_char, key: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        match unsafe { (ini.as_mut(), bytes(section), bytes(key)) } {
            (Some(ini), Some(section), Some(key)) => ini.remove(section, key).into(),
            _ => 0,
        }
    }
    /// The caller frees the result with `free`.
    ///
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_text(ini: *const Ini, size: *mut usize) -> *mut u8 {
        unsafe extern "C" {
            fn malloc(bytes: usize) -> *mut std::ffi::c_void;
        }
        // SAFETY: the caller's promise; the block holds the text and its NUL.
        unsafe {
            let text = (*ini).text();
            let out = malloc(text.len() + 1).cast::<u8>();
            if out.is_null() {
                return null_mut();
            }
            std::ptr::copy_nonoverlapping(text.as_ptr(), out, text.len());
            out.add(text.len()).write(0);
            if !size.is_null() {
                size.write(text.len());
            }
            out
        }
    }
    /// # Safety
    /// See `fgo_settings_default`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ini_write(ini: *const Ini, path: *const c_char) -> c_int {
        // SAFETY: the caller's promise.
        unsafe { ini.as_ref().zip(bytes(path)) }.is_some_and(|(ini, path)| ini.write(path)).into()
    }
}
