//! The English pack of FGOAC scooby, kept up to date from its GitHub releases.
//!
//! Only the text of the player's own game build is taken from a release, and it is installed beside the saves
//! (`<state>/language/<version>`), never in the game's folder. A release is 1.2 GB for every game build together, so its
//! file list is read first: when the files for this game are the ones already here, nothing is downloaded. What is
//! installed comes only from a zip whose signature (the project's release keys, as its own launcher checks) is right.
use super::{
    config::{Config, slashes},
    ini::replace_file,
};
use base64::{Engine, prelude::BASE64_STANDARD};
use ring::{digest, signature};
use serde_json::Value;
use std::{
    collections::HashMap,
    fs::{self, File, OpenOptions},
    io::{self, Read, Seek, SeekFrom, Write},
    path::{Component, Path, PathBuf},
    sync::{Arc, Mutex},
    time::Duration,
};

/// The build of `ago.exe`, from its PE header.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Build {
    /// 11.51, the one build the recompiler and the runtime know.
    V1151,
    /// Any other build, such as 11.00: not playable.
    Other,
    Unreadable,
}
impl Build {
    pub fn of(image: &Path) -> Self {
        let mut head = Vec::new();
        if File::open(image).and_then(|f| f.take(4096).read_to_end(&mut head)).is_err() {
            return Self::Unreadable;
        }
        let word = |at: usize| head.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
        let Some(pe) = word(0x3c).map(|v| v as usize).filter(|&pe| head.starts_with(b"MZ") && pe < 4096 && word(pe) == Some(0x4550)) else {
            return Self::Unreadable;
        };
        match (word(pe + 8), word(pe + 24 + 56)) {
            (Some(0x65C5_AF1E), Some(0x0203_9000)) => Self::V1151,
            (Some(_), Some(_)) => Self::Other,
            _ => Self::Unreadable,
        }
    }
}
/// Where a release, and a game folder it was installed in, keep the English files of 11.51.
const FOLDER: &str = "App/Localization/en-fgoac/";

/// Where releases come from. Replaced in the tests.
#[derive(Clone)]
pub struct Source {
    pub latest: String,
    /// Uncompressed P-256 points.
    pub keys: Vec<Vec<u8>>,
}
impl Default for Source {
    fn default() -> Self {
        /* UpdateSettings.cs of the project: primary and backup release keys, SubjectPublicKeyInfo */
        let keys = [
            "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEkmEiUuGCGZ6irnecUpAOx+2lN2rQrxwP9nFoax9/fSNSGXhmK3ceRhXF8MkHZuDBBEZRufdge9TWCxcySpJt2A==",
            "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEXfotfzDzGlDQneNSzT5Bd0a6lo1hL3S5Z2pUYFUUmMUUSO3xyghuLg7dVvJ2rVj8cDsdUIVdITUtWaxQsKbrRw==",
        ];
        let point = |k: &str| BASE64_STANDARD.decode(k).ok().and_then(|der| der.len().checked_sub(65).map(|at| der[at..].to_vec()));
        Self { latest: "https://api.github.com/repos/githubuser420x/FGOAC-scooby/releases/latest".into(), keys: keys.into_iter().filter_map(point).collect() }
    }
}

/// True when a line of `text` signs "FGOAC-scooby {version} {sha256}" with one of the keys.
pub fn signed(keys: &[Vec<u8>], version: &str, sha256: &str, text: &str) -> bool {
    let statement = format!("FGOAC-scooby {version} {sha256}");
    text.lines().filter_map(|l| BASE64_STANDARD.decode(l.trim()).ok()).any(|sig| {
        keys.iter().any(|k| signature::UnparsedPublicKey::new(&signature::ECDSA_P256_SHA256_FIXED, k).verify(statement.as_bytes(), &sig).is_ok())
    })
}

#[derive(Clone, Debug, PartialEq)]
pub enum Status {
    /// Nothing asked yet.
    Idle,
    Checking,
    /// Bytes so far, bytes in all.
    Downloading(String, u64, u64),
    Installing(String),
    /// The files here are those of this release.
    UpToDate(String),
    /// This release was just installed.
    Installed(String),
    Failed(String),
}

/// `<state>/language/state.json`.
#[derive(Clone, Debug, Default, PartialEq)]
struct Record {
    /// Folder name of the pack in use; empty = the pack in the game's folder.
    active: String,
    /// The pack before it: kept, a game that is still running may read from it.
    previous: String,
    /// Release folder the pack was made from (the game build it is for).
    folder: String,
    /// Last release whose files are known to be the ones in use.
    checked: String,
}
impl Record {
    fn read(dir: &Path) -> Self {
        let v: Value = fs::read(dir.join("state.json")).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or_default();
        let text = |k: &str| v.get(k).and_then(Value::as_str).unwrap_or("").to_owned();
        Self { active: text("active"), previous: text("previous"), folder: text("folder"), checked: text("checked") }
    }
    fn write(&self, dir: &Path) -> io::Result<()> {
        fs::create_dir_all(dir)?;
        let v = serde_json::json!({"active": self.active, "previous": self.previous, "folder": self.folder, "checked": self.checked});
        replace_file(&dir.join("state.json"), format!("{v:#}\n").as_bytes())
    }
}

fn directory(cfg: &Config) -> PathBuf {
    Path::new(&cfg.profiles).parent().unwrap_or(Path::new(".")).join("language")
}
fn plain_name(name: &str) -> bool {
    !name.is_empty() && !name.starts_with('.') && name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-')
}
/// The installed pack for this game build, when there is one. None = the game folder's own pack is used.
pub fn installed(cfg: &Config) -> Option<PathBuf> {
    let dir = directory(cfg);
    let r = Record::read(&dir);
    let pack = dir.join(&r.active);
    (plain_name(&r.active) && r.folder == FOLDER && pack.join("rom").is_dir()).then_some(pack)
}
fn in_game(cfg: &Config) -> PathBuf {
    let app = Path::new(&cfg.image).parent().unwrap_or(Path::new("."));
    app.join(FOLDER.trim_start_matches("App/"))
}
/// True when some English pack can be used at all.
pub fn available(cfg: &Config) -> bool {
    installed(cfg).is_some() || in_game(cfg).join("rom").is_dir()
}

/// The pack the game should use, and the list of its files that were made for another copy of the game than this one.
///
/// A pack names the original each of its files replaces (`fgoac-overrides.json`: name, SHA-256). Where the player's own file
/// is another one, that one must stay: the translation would undo what the file changed. The list is a file, one name per
/// line, beside the packs; it is made again only when the pack or one of those game files changed.
pub fn in_use(cfg: &Config) -> Option<(PathBuf, Option<PathBuf>)> {
    let pack = installed(cfg).or_else(|| Some(in_game(cfg)).filter(|p| p.join("rom").is_dir()))?;
    let (dir, app) = (directory(cfg), Path::new(&cfg.image).parent().unwrap_or(Path::new(".")).to_owned());
    let kept = foreign(&pack, &app, &dir).unwrap_or_default();
    Some((pack, (!kept.is_empty()).then(|| dir.join("kept.txt"))))
}
fn foreign(pack: &Path, app: &Path, dir: &Path) -> io::Result<Vec<String>> {
    let Ok(text) = fs::read(pack.join("fgoac-overrides.json")) else { return Ok(vec![]) };
    let v: Value = serde_json::from_slice(text.strip_prefix(b"\xef\xbb\xbf").unwrap_or(&text)).map_err(|e| bad(e.to_string()))?;
    let mut made_for: Vec<(&String, String)> =
        v["files"].as_object().into_iter().flatten().map(|(name, sum)| (name, sum.as_str().unwrap_or("").to_ascii_lowercase())).collect();
    made_for.sort();
    let mut state = digest::Context::new(&digest::SHA256);
    state.update(&text);
    state.update(slashes(app).as_bytes());
    for (name, _) in &made_for {
        let known = fs::metadata(app.join(name)).ok();
        let time = known.as_ref().and_then(|m| m.modified().ok()).and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok());
        state.update(format!("{:?}{:?}", known.map(|m| m.len()), time).as_bytes());
    }
    let state = hex(state.finish().as_ref());
    let (list, note) = (dir.join("kept.txt"), dir.join("kept.json"));
    let read = |v: &Value| v["names"].as_array().map(|names| names.iter().filter_map(|n| n.as_str().map(str::to_owned)).collect::<Vec<_>>());
    if let Some(v) = fs::read(&note).ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok()).filter(|v| v["state"] == state.as_str())
        && let Some(names) = read(&v)
        && (names.is_empty() || list.is_file())
    {
        return Ok(names);
    }
    /* a file the game does not have is one the pack adds */
    let other = |(name, sum): &(&String, String)| match File::open(app.join(name)).and_then(hash) {
        Ok(own) => own != *sum,
        Err(e) => e.kind() != io::ErrorKind::NotFound,
    };
    let names: Vec<String> = std::thread::scope(|s| {
        let parts: Vec<_> = made_for
            .chunks(made_for.len().div_ceil(4).max(1))
            .map(|part| s.spawn(move || part.iter().filter(|f| other(f)).map(|f| f.0.clone()).collect::<Vec<_>>()))
            .collect();
        parts.into_iter().flat_map(|p| p.join().unwrap_or_default()).collect()
    });
    fs::create_dir_all(dir)?;
    replace_file(&list, names.iter().flat_map(|n| [n.as_bytes(), b"\n"].concat()).collect::<Vec<u8>>().as_slice())?;
    replace_file(&note, format!("{:#}\n", serde_json::json!({"state": state, "names": names})).as_bytes())?;
    Ok(names)
}

/// Background check, and update when the files changed.
#[derive(Clone, Default)]
pub struct Updater {
    state: Arc<Mutex<Option<Status>>>,
}
impl Updater {
    pub fn status(&self) -> Status {
        self.state.lock().unwrap_or_else(|e| e.into_inner()).clone().unwrap_or(Status::Idle)
    }
    pub fn busy(&self) -> bool {
        matches!(self.status(), Status::Checking | Status::Downloading(..) | Status::Installing(_))
    }
    /// `force`: compare the files even if this release was already checked.
    pub fn start(&self, cfg: &Config, force: bool, wake: impl Fn() + Send + 'static) {
        if self.busy() {
            return;
        }
        let (me, cfg) = (self.clone(), cfg.clone());
        me.set(Status::Checking);
        std::thread::spawn(move || {
            let tell = |s| {
                me.set(s);
                wake();
            };
            let end = update(&cfg, &Source::default(), force, &tell).unwrap_or_else(|e| Status::Failed(e.to_string()));
            in_use(&cfg); /* the comparison is ready before the game is started */
            tell(end);
        });
    }
    fn set(&self, s: Status) {
        *self.state.lock().unwrap_or_else(|e| e.into_inner()) = Some(s);
    }
}

fn bad(text: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, text.into())
}
fn net(e: ureq::Error) -> io::Error {
    match e {
        ureq::Error::Io(e) => e,
        e => io::Error::other(e.to_string()),
    }
}
fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}
fn hash(mut from: impl Read) -> io::Result<String> {
    let (mut sum, mut buffer) = (digest::Context::new(&digest::SHA256), vec![0u8; 1 << 20]);
    loop {
        match from.read(&mut buffer)? {
            0 => return Ok(hex(sum.finish().as_ref())),
            n => sum.update(&buffer[..n]),
        }
    }
}

struct Release {
    version: String,
    zip: String,
    signature: String,
    size: u64,
}
fn latest(agent: &ureq::Agent, url: &str) -> io::Result<Release> {
    let text = agent.get(url).call().map_err(net)?.body_mut().read_to_string().map_err(net)?;
    let v: Value = serde_json::from_str(&text).map_err(|e| bad(e.to_string()))?;
    let version = v["tag_name"].as_str().map(|t| t.trim_start_matches('v').to_owned()).filter(|t| plain_name(t)).ok_or_else(|| bad("the release has no version"))?;
    let assets = v["assets"].as_array().cloned().unwrap_or_default();
    let find = |end: &str| assets.iter().find(|a| a["name"].as_str().is_some_and(|n| n.starts_with("FGOAC-scooby-v") && n.ends_with(end)));
    let link = |a: &Value| a["browser_download_url"].as_str().unwrap_or("").to_owned();
    let zip = find(".zip").ok_or_else(|| bad("the release has no zip"))?;
    Ok(Release { version, zip: link(zip), size: zip["size"].as_u64().unwrap_or(0), signature: find(".zip.sig").map(link).unwrap_or_default() })
}

/// A remote file read in pieces, so the list inside a zip can be read without the zip.
struct Remote<'a> {
    agent: &'a ureq::Agent,
    url: &'a str,
    size: u64,
    at: u64,
    piece: (u64, Vec<u8>),
}
impl Read for Remote<'_> {
    fn read(&mut self, to: &mut [u8]) -> io::Result<usize> {
        if self.at >= self.size || to.is_empty() {
            return Ok(0);
        }
        let end = self.piece.0 + self.piece.1.len() as u64;
        if self.at < self.piece.0 || self.at >= end {
            let last = (self.at + (1 << 20)).min(self.size) - 1;
            let answer = self.agent.get(self.url).header("Range", format!("bytes={}-{last}", self.at)).call().map_err(net)?;
            if answer.status() != 206 {
                return Err(bad("the server does not send parts of a file"));
            }
            let mut data = Vec::new();
            answer.into_body().into_reader().take(1 << 20).read_to_end(&mut data)?;
            if data.is_empty() {
                return Err(io::ErrorKind::UnexpectedEof.into());
            }
            self.piece = (self.at, data);
        }
        let from = &self.piece.1[(self.at - self.piece.0) as usize..];
        let n = from.len().min(to.len());
        to[..n].copy_from_slice(&from[..n]);
        self.at += n as u64;
        Ok(n)
    }
}
impl Seek for Remote<'_> {
    fn seek(&mut self, to: SeekFrom) -> io::Result<u64> {
        let at = match to {
            SeekFrom::Start(n) => Some(n),
            SeekFrom::End(n) => self.size.checked_add_signed(n),
            SeekFrom::Current(n) => self.at.checked_add_signed(n),
        };
        self.at = at.ok_or(io::ErrorKind::InvalidInput)?;
        Ok(self.at)
    }
}

/// Path inside the pack -> SHA-256, from the release's manifest.
fn listed<R: Read + Seek>(zip: &mut zip::ZipArchive<R>, folder: &str) -> io::Result<HashMap<String, String>> {
    let mut text = String::new();
    zip.by_name("manifest.json").map_err(|e| bad(e.to_string()))?.take(64 << 20).read_to_string(&mut text)?;
    let v: Value = serde_json::from_str(text.trim_start_matches('\u{feff}')).map_err(|e| bad(e.to_string()))?;
    let mut files = HashMap::new();
    for (name, sum) in v["files"].as_object().ok_or_else(|| bad("the release lists no files"))? {
        if let Some(inside) = name.replace('\\', "/").strip_prefix(folder) {
            /* nothing may land outside the pack's own folder */
            if inside.contains(':') || !Path::new(inside).components().all(|c| matches!(c, Component::Normal(_))) {
                return Err(bad(format!("refused path {inside:?}")));
            }
            files.insert(inside.to_owned(), sum.as_str().unwrap_or("").to_ascii_lowercase());
        }
    }
    if files.keys().any(|k| k.starts_with("rom/")) { Ok(files) } else { Err(bad("the release has no English files for this game version")) }
}

fn same_files(pack: &Path, files: &HashMap<String, String>) -> bool {
    let list: Vec<_> = files.iter().collect();
    /* a missing file ends it before anything is read */
    list.iter().all(|(name, _)| pack.join(name).is_file())
        && std::thread::scope(|s| {
            let parts: Vec<_> = list
                .chunks(list.len().div_ceil(4).max(1))
                .map(|part| s.spawn(move || part.iter().all(|(name, sum)| File::open(pack.join(name)).and_then(hash).is_ok_and(|h| h == **sum))))
                .collect();
            parts.into_iter().all(|p| p.join().unwrap_or(false))
        })
}

/// The whole check. Returns `UpToDate` or `Installed`.
pub fn update(cfg: &Config, source: &Source, force: bool, tell: &dyn Fn(Status)) -> io::Result<Status> {
    tell(Status::Checking);
    /* an error only means it was set before */
    #[allow(deprecated)] /* ring builds with the plain C compilers this project already uses */
    let _ = rustls::crypto::ring::default_provider().install_default();
    let agent: ureq::Agent = ureq::Agent::config_builder()
        .user_agent("fgo-launcher")
        .timeout_connect(Some(Duration::from_secs(20)))
        .timeout_recv_response(Some(Duration::from_secs(30)))
        .build()
        .into();
    let (dir, folder) = (directory(cfg), FOLDER);
    let release = latest(&agent, &source.latest)?;
    let mut record = Record::read(&dir);
    let current = installed(cfg).unwrap_or_else(|| in_game(cfg));
    if !force && record.checked == release.version && record.folder == folder && current.join("rom").is_dir() {
        return Ok(Status::UpToDate(release.version));
    }
    let remote = Remote { agent: &agent, url: &release.zip, size: release.size, at: 0, piece: (0, Vec::new()) };
    let files = listed(&mut zip::ZipArchive::new(remote).map_err(|e| bad(e.to_string()))?, folder)?;
    if same_files(&current, &files) {
        if installed(cfg).is_none() {
            record.active.clear();
        }
        (record.folder, record.checked) = (folder.to_owned(), release.version.clone());
        record.write(&dir)?;
        return Ok(Status::UpToDate(release.version));
    }

    fs::create_dir_all(&dir)?;
    let part = dir.join(format!("download-{}.zip.part", release.version));
    let mut zip = fetch(&agent, &release, &part, tell)?;
    tell(Status::Installing(release.version.clone()));
    zip.rewind()?;
    let sum = hash(&mut zip)?;
    let sig = if release.signature.is_empty() { String::new() } else { agent.get(&release.signature).call().map_err(net)?.body_mut().read_to_string().map_err(net)? };
    if !signed(&source.keys, &release.version, &sum, &sig) {
        drop(zip);
        fs::remove_file(&part)?;
        return Err(bad("the download does not carry the project's signature; nothing was installed"));
    }
    /* same open file from the check to the end of the unpacking */
    let staging = dir.join(".unpacking");
    if staging.exists() {
        fs::remove_dir_all(&staging)?;
    }
    zip.rewind()?;
    unpack(&mut zip::ZipArchive::new(&mut zip).map_err(|e| bad(e.to_string()))?, folder, &staging)?;
    let mut name = release.version.clone();
    for n in 2.. {
        if !dir.join(&name).exists() {
            break;
        }
        name = format!("{}-{n}", release.version);
    }
    fs::rename(&staging, dir.join(&name))?;
    let old = std::mem::replace(&mut record.active, name);
    let older = std::mem::replace(&mut record.previous, old);
    (record.folder, record.checked) = (folder.to_owned(), release.version.clone());
    record.write(&dir)?;
    drop(zip);
    let _ = fs::remove_file(&part);
    if plain_name(&older) && older != record.previous && older != record.active {
        let _ = fs::remove_dir_all(dir.join(older));
    }
    Ok(Status::Installed(release.version))
}

/// The zip, continuing an interrupted download.
fn fetch(agent: &ureq::Agent, release: &Release, part: &Path, tell: &dyn Fn(Status)) -> io::Result<File> {
    let mut file = OpenOptions::new().read(true).write(true).create(true).truncate(false).open(part)?;
    let mut have = file.metadata()?.len();
    if have > release.size {
        file.set_len(0)?;
        have = 0;
    }
    if have < release.size {
        let answer = agent.get(&release.zip).header("Range", format!("bytes={have}-")).call().map_err(net)?;
        if answer.status() != 206 {
            file.set_len(0)?;
            have = 0;
        }
        file.seek(SeekFrom::Start(have))?;
        let (mut body, mut buffer, mut told) = (answer.into_body().into_reader(), vec![0u8; 1 << 18], u64::MAX);
        loop {
            if told == u64::MAX || have - told >= 4 << 20 {
                tell(Status::Downloading(release.version.clone(), have, release.size));
                told = have;
            }
            let n = body.read(&mut buffer)?;
            if n == 0 {
                break;
            }
            file.write_all(&buffer[..n])?;
            have += n as u64;
        }
        file.sync_all()?;
    }
    if have == release.size { Ok(file) } else { Err(io::Error::new(io::ErrorKind::UnexpectedEof, "the download stopped early; it continues at the next check")) }
}

/// The files of one game build, each checked against the manifest while it is written.
fn unpack<R: Read + Seek>(zip: &mut zip::ZipArchive<R>, folder: &str, to: &Path) -> io::Result<()> {
    let files = listed(zip, folder)?;
    let mut places: HashMap<String, usize> = HashMap::new();
    for i in 0..zip.len() {
        let name = zip.by_index_raw(i).map_err(|e| bad(e.to_string()))?.name().replace('\\', "/");
        places.insert(name, i);
    }
    for (name, sum) in &files {
        let missing = || bad(format!("{name} is missing from the release"));
        let mut entry = zip.by_index(*places.get(&format!("payload/{folder}{name}")).ok_or_else(missing)?).map_err(|e| bad(e.to_string()))?;
        let path = to.join(name);
        fs::create_dir_all(path.parent().unwrap_or(to))?;
        io::copy(&mut entry, &mut File::create(&path)?)?;
        if hash(File::open(&path)?)? != *sum {
            return Err(bad(format!("{} does not match the release's list", slashes(&path))));
        }
    }
    Ok(())
}
