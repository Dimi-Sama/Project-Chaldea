//! The launcher keeps itself up to date from the project's own releases, in the folder it is in.
//!
//! The new version is downloaded and unpacked beside the old one, in `.chaldea-update`, and checked against the SHA-256 that
//! GitHub gives. Then its files take the place of the old ones, the launcher last; files that only the old version had go.
//! Nothing else in the folder is touched: saves, settings and the recompiled game stay. An update that was cut short is
//! finished at the next start. Under another launcher (`hosted`), which brings the updates itself, nothing here runs.
use super::{
    hosted,
    net::{agent, bad, fetch, hash, net},
};
use serde_json::Value;
use std::{
    fs::{self, File},
    io::{self, Seek},
    path::{Component, Path, PathBuf},
    process::Command,
    sync::{Arc, Mutex},
    time::Duration,
};

pub const CHANNELS: &[&str] = &["stable", "beta", "off"];
/// The version of a released launcher; a build of one's own has none, and never replaces itself.
pub const VERSION: Option<&str> = match option_env!("CHALDEA_VERSION") {
    Some(v) if !v.is_empty() => Some(v),
    _ => None,
};
const FOLDER: &str = ".chaldea-update";
/// More than any version has, so that a wrong answer does not fill the disk.
const MOST: u64 = 600 << 20;

/// 0.1.3-beta.2 comes before 0.1.3, which has no such number.
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug)]
pub struct Version([u32; 3], u32);
impl Version {
    pub fn parse(text: &str) -> Option<Self> {
        let (numbers, beta) = match text.split_once("-beta.") {
            Some((n, b)) => (n, b.parse().ok()?),
            None => (text, u32::MAX),
        };
        let numbers: Option<Vec<u32>> = numbers.split('.').map(|n| n.parse().ok()).collect();
        Some(Self(numbers?.try_into().ok()?, beta))
    }
    pub fn is_beta(self) -> bool {
        self.1 != u32::MAX
    }
}

/// How the player got this program, which is how the new one has to come.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    Zip,
    Tar,
    AppImage,
}
impl Kind {
    pub fn file(self, version: &str) -> String {
        let end = match self {
            Self::Zip => "Windows-x64.zip",
            Self::Tar => "Linux-x86_64.tar.gz",
            Self::AppImage => "Linux-x86_64.AppImage",
        };
        format!("Project-Chaldea-v{version}-{end}")
    }
}

/// Where the releases are.
#[derive(Clone, Debug)]
pub struct Source {
    pub list: String,
    pub files: String,
}
impl Default for Source {
    fn default() -> Self {
        /* a build that tests the update uses another server; it cannot be changed from outside */
        if let Some(server) = option_env!("CHALDEA_UPDATE_SERVER").filter(|s| !s.is_empty()) {
            return Self { list: format!("{server}/list"), files: format!("{server}/") };
        }
        Self {
            list: "https://api.github.com/repos/Dimi-Sama/Project-Chaldea/releases?per_page=30".into(),
            files: "https://github.com/Dimi-Sama/Project-Chaldea/releases/download/".into(),
        }
    }
}

#[derive(Clone, PartialEq, Debug)]
pub struct New {
    pub version: String,
    pub url: String,
    pub size: u64,
    pub sha256: String,
    /// What is new, in a few lines.
    pub notes: Vec<String>,
}
/// The first points of a release's text, each as short as it says itself: the bold words that it begins with, else its first
/// sentence. What comes under "Known" is not news.
pub fn brief(text: &str) -> Vec<String> {
    const LINES: usize = 6;
    const LETTERS: usize = 140;
    let mut points: Vec<String> = Vec::new();
    let mut inside = false;
    for line in text.lines() {
        if let Some(title) = line.strip_prefix('#') {
            if title.trim_start_matches('#').trim().starts_with("Known") {
                break;
            }
            inside = false;
        } else if let Some(point) = line.strip_prefix("- ") {
            points.push(point.trim().into());
            inside = true;
        } else if inside && line.starts_with("  ") && !line.trim().is_empty() {
            let point = points.last_mut().expect("inside one");
            *point = format!("{point} {}", line.trim());
        } else {
            inside = false;
        }
    }
    let short = |point: String| {
        let bold = point.strip_prefix("**").and_then(|p| p.split_once("**")).map(|(bold, _)| bold.to_owned());
        let text = bold.unwrap_or_else(|| point.split_once(". ").map_or(point.clone(), |(first, _)| first.to_owned()));
        let text: String = text.replace("**", "").replace('`', "").chars().filter(|c| !c.is_control()).collect();
        let text = text.trim().trim_end_matches(['.', ':']).trim_end();
        if text.chars().count() > LETTERS { text.chars().take(LETTERS - 1).chain(['…']).collect() } else { text.to_owned() }
    };
    points.into_iter().map(short).filter(|p| !p.is_empty()).take(LINES).collect()
}
/// The newest version of the channel in GitHub's list, if it is newer than `own`.
pub fn newest(list: &str, channel: &str, own: &str, kind: Kind, files: &str) -> io::Result<Option<New>> {
    let odd = || bad("GitHub's list of versions makes no sense");
    let list: Value = serde_json::from_str(list).map_err(|_| odd())?;
    let own = Version::parse(own).ok_or_else(odd)?;
    let offer = |r: &Value| {
        let name = r["tag_name"].as_str()?.strip_prefix('v')?;
        let version = Version::parse(name)?;
        let beta = r["prerelease"].as_bool()? || version.is_beta();
        if version <= own || r["draft"] == true || (beta && channel != "beta") {
            return None;
        }
        let file = kind.file(name);
        let a = r["assets"].as_array()?.iter().find(|a| a["name"] == *file)?;
        let url = a["browser_download_url"].as_str().filter(|u| u.starts_with(files))?;
        let sha256 = a["digest"].as_str()?.strip_prefix("sha256:")?;
        let size = a["size"].as_u64().filter(|n| (1..=MOST).contains(n))?;
        let notes = brief(r["body"].as_str().unwrap_or_default());
        Some((version, New { version: name.into(), url: url.into(), size, sha256: sha256.into(), notes }))
    };
    Ok(list.as_array().ok_or_else(odd)?.iter().filter_map(offer).max_by_key(|(v, _)| *v).map(|(_, n)| n))
}

/// This installation: its kind, the folder it is in, and the file that is started.
#[derive(Clone, Debug)]
pub struct Place {
    pub kind: Kind,
    pub root: PathBuf,
    pub program: PathBuf,
}
impl Place {
    /// None when this program must not replace itself.
    pub fn own() -> Option<Self> {
        VERSION.filter(|_| !hosted::hosted() && hosted::data().is_none())?;
        let program = std::env::current_exe().ok()?; /* on Linux "… (deleted)" once replaced: asked before that */
        if let Some(image) = std::env::var_os("APPIMAGE").map(PathBuf::from).filter(|p| cfg!(unix) && p.is_file()) {
            return Some(Self { kind: Kind::AppImage, root: image.parent()?.to_owned(), program: image });
        }
        /* an AppImage that was unpacked by hand is not one of the kinds */
        let root = program.parent()?.parent()?.to_owned();
        let kind = if cfg!(windows) { Kind::Zip } else { Kind::Tar };
        root.join("recomplauncher.json").is_file().then_some(Self { kind, root, program })
    }
    fn work(&self) -> PathBuf {
        self.root.join(FOLDER)
    }
    /// Written when everything of the new version is there: its version.
    fn mark(&self) -> PathBuf {
        self.work().join("ready")
    }
    /// The version that is unpacked and waits to be put in place.
    pub fn waiting(&self) -> Option<String> {
        fs::read_to_string(self.mark()).ok().filter(|v| Version::parse(v).is_some())
    }
    /// At the start of the launcher, before its window: puts the version that waits in place. True: start again.
    /// One that was begun is finished; one that the channel does not offer any more is thrown away.
    pub fn at_start(&self, own: &str, channel: &str) -> io::Result<bool> {
        let version = |v: &str| Version::parse(v);
        let wanted = self.waiting().as_deref().and_then(version).filter(|v| self.work().join("old").is_dir() || (Some(*v) > version(own) && channel != "off" && (channel == "beta" || !v.is_beta())));
        if wanted.is_some() {
            return self.apply().map(|()| true);
        }
        let _ = fs::remove_file(self.mark());
        Ok(false)
    }

    /// Downloads `new` and unpacks it beside this version. `tell` gets the bytes that are here.
    pub fn stage(&self, new: &New, tell: &dyn Fn(u64)) -> io::Result<()> {
        let work = self.work();
        let _ = fs::remove_file(self.mark());
        fs::create_dir_all(&work).map_err(|e| io::Error::new(e.kind(), format!("{} cannot be written to: {e}", self.root.display())))?;
        for left in ["new", "old"] {
            let _ = fs::remove_dir_all(work.join(left));
        }
        let part = work.join(format!("download-{}", new.version));
        for e in fs::read_dir(&work)?.flatten().filter(|e| e.path() != part && e.file_name().to_string_lossy().starts_with("download-")) {
            let _ = fs::remove_file(e.path());
        }
        let mut file = fetch(&agent(), &new.url, new.size, &part, tell)?;
        file.rewind()?;
        if hash(&mut file)? != new.sha256.to_ascii_lowercase() {
            drop(file);
            fs::remove_file(&part)?;
            return Err(bad("the download is damaged, nothing was changed"));
        }
        let to = work.join("new");
        fs::create_dir_all(&to)?;
        file.rewind()?;
        match self.kind {
            Kind::AppImage => {
                drop(file);
                fs::rename(&part, to.join(self.program.file_name().ok_or(io::ErrorKind::NotFound)?))?;
            }
            Kind::Zip => unzip(file, &to)?,
            Kind::Tar => {
                drop(file);
                let done = Command::new("tar").arg("-xzf").arg(&part).arg("-C").arg(&to).arg("--strip-components=1").status()?;
                if !done.success() {
                    return Err(bad("the archive could not be unpacked"));
                }
            }
        }
        let _ = fs::remove_file(&part);
        let program = to.join(self.program.strip_prefix(&self.root).map_err(|_| io::ErrorKind::NotFound)?);
        if !program.is_file() {
            return Err(bad("the new version has no launcher"));
        }
        #[cfg(unix)]
        fs::set_permissions(&program, std::os::unix::fs::PermissionsExt::from_mode(0o755))?;
        fs::write(self.mark(), &new.version)
    }

    /// Puts the version that waits in the place of this one. When that fails, the files of this one are put back.
    pub fn apply(&self) -> io::Result<()> {
        let (new, old) = (self.work().join("new"), self.work().join("old"));
        let program = self.program.strip_prefix(&self.root).map_err(|_| io::ErrorKind::NotFound)?.to_owned();
        fs::create_dir_all(&old)?; /* from here on this update is begun */
        let mut names = Vec::new();
        walk(&new, Path::new(""), &mut names)?;
        /* the launcher last: until then the old one can finish this at its next start */
        names.sort_by_key(|n| *n == program);
        /* what an update that was cut short has already put in place counts as well */
        let gone: Vec<PathBuf> = if self.kind == Kind::AppImage { vec![] } else { listed(&self.root).into_iter().chain(listed(&old)).collect() };
        let (listed_new, listed_there) = (listed(&new), listed(&self.root));
        let kept = |n: &PathBuf| names.contains(n) || (!listed_new.is_empty() && listed_new.contains(n)) || (listed_new.is_empty() && listed_there.contains(n));
        let mut moved: Vec<(PathBuf, bool)> = Vec::new();
        let result = (|| {
            for name in &names {
                let (from, to, aside) = (new.join(name), self.root.join(name), old.join(name));
                if let Some(folder) = to.parent() {
                    fs::create_dir_all(folder)?;
                }
                let there = to.exists();
                if there {
                    fs::create_dir_all(aside.parent().unwrap_or(&old))?;
                    let _ = fs::remove_file(&aside);
                    move_file(&to, &aside)?;
                }
                moved.push((name.clone(), there));
                move_file(&from, &to)?;
            }
            Ok(())
        })();
        if let Err(e) = result {
            for (name, there) in moved.iter().rev() {
                let to = self.root.join(name);
                if to.exists() {
                    let _ = fs::rename(&to, new.join(name));
                }
                if *there {
                    let _ = fs::rename(old.join(name), &to);
                }
            }
            let _ = fs::remove_file(self.mark());
            return Err(e);
        }
        for name in gone.iter().filter(|n| !kept(n)) {
            let _ = fs::remove_file(self.root.join(name));
        }
        fs::remove_file(self.mark())
    }

    /// Takes away what an update left; waits for the old launcher to end. A download that can go on stays.
    fn clean(&self) {
        let work = self.work();
        if !work.is_dir() || self.waiting().is_some() {
            return;
        }
        for _ in 0..40 {
            let left = ["new", "old"].iter().filter(|n| fs::remove_dir_all(work.join(n)).is_err() && work.join(n).exists()).count();
            if left == 0 {
                break;
            }
            std::thread::sleep(Duration::from_millis(500));
        }
        let _ = fs::remove_dir(&work); /* only when nothing is in it */
    }

    /// Starts the launcher that is there now, with what this one was started with. Returns only when that is over here.
    pub fn restart(&self) -> io::Result<()> {
        let mut next = Command::new(&self.program);
        next.args(std::env::args_os().skip(1));
        for name in ["APPIMAGE", "APPDIR", "ARGV0", "OWD"] {
            next.env_remove(name);
        }
        #[cfg(unix)]
        return Err(std::os::unix::process::CommandExt::exec(&mut next)); /* the same process: Steam keeps following it */
        #[cfg(not(unix))]
        next.spawn().map(drop)
    }
}

/// Another name for a file; a virus scanner may hold a new one for a moment.
fn move_file(from: &Path, to: &Path) -> io::Result<()> {
    let mut last = fs::rename(from, to);
    for _ in 0..if cfg!(windows) { 20 } else { 0 } {
        if last.is_ok() {
            break;
        }
        std::thread::sleep(Duration::from_millis(100));
        last = fs::rename(from, to);
    }
    last.map_err(|e| io::Error::new(e.kind(), format!("{}: {e}", to.display())))
}
fn walk(at: &Path, name: &Path, out: &mut Vec<PathBuf>) -> io::Result<()> {
    for e in fs::read_dir(at.join(name))? {
        let e = e?;
        let name = name.join(e.file_name());
        if e.file_type()?.is_dir() { walk(at, &name, out)? } else { out.push(name) }
    }
    Ok(())
}
/// The files that a version's own list names. Never a path out of its folder.
fn listed(root: &Path) -> Vec<PathBuf> {
    let text = ["manifest.txt", "MANIFEST.txt"].iter().find_map(|n| fs::read_to_string(root.join(n)).ok()).unwrap_or_default();
    let name = |line: &str| {
        let (sum, name) = line.split_at_checked(64)?;
        let name = name.trim_start_matches([' ', '*']).trim_start_matches("./").trim_end();
        let path = Path::new(name);
        let inside = !name.is_empty() && path.components().all(|c| matches!(c, Component::Normal(_)));
        (inside && sum.bytes().all(|b| b.is_ascii_hexdigit()) && !name.starts_with("isolated")).then(|| path.components().collect())
    };
    text.lines().filter_map(name).collect()
}
fn unzip(file: File, to: &Path) -> io::Result<()> {
    let mut zip = zip::ZipArchive::new(file).map_err(|e| bad(e.to_string()))?;
    for i in 0..zip.len() {
        let mut from = zip.by_index(i).map_err(|e| bad(e.to_string()))?;
        let name = from.enclosed_name().ok_or_else(|| bad("the archive has a path out of its folder"))?;
        /* everything is in one folder of the archive */
        let name: PathBuf = name.components().skip(1).collect();
        if from.is_dir() || name.as_os_str().is_empty() {
            continue;
        }
        let path = to.join(name);
        fs::create_dir_all(path.parent().unwrap_or(to))?;
        io::copy(&mut from, &mut File::create(path)?)?;
    }
    Ok(())
}

/// Looks, downloads and puts in place, all at once. The new version, if there was one.
pub fn now(place: &Place, own: &str, channel: &str, source: &Source) -> io::Result<Option<String>> {
    place.clean();
    let list = agent().get(&source.list).call().map_err(net)?.body_mut().read_to_string().map_err(net)?;
    let Some(new) = newest(&list, channel, own, place.kind, &source.files)? else { return Ok(None) };
    place.stage(&new, &|_| {})?;
    place.apply()?;
    if cfg!(unix) {
        place.clean(); /* Windows does not let go of this program before it ends: the next start does it */
    }
    Ok(Some(new.version))
}

#[derive(Clone, Debug, Default, PartialEq)]
pub enum Status {
    #[default]
    Idle,
    Checking,
    UpToDate,
    Downloading(String, u64, u64),
    /// Unpacked; it takes the place of this one as soon as nothing else is going on.
    Ready(String),
    Failed(String),
}
/// Looks for a new version in the background, and gets it.
#[derive(Clone, Default)]
pub struct Updater(Arc<Mutex<Status>>, Arc<Mutex<Vec<String>>>);
impl Updater {
    /// What is new in the version that was found.
    pub fn notes(&self) -> Vec<String> {
        self.1.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }
    pub fn status(&self) -> Status {
        self.0.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }
    pub fn busy(&self) -> bool {
        matches!(self.status(), Status::Checking | Status::Downloading(..) | Status::Ready(_))
    }
    pub fn failed(&self, why: String) {
        self.set(Status::Failed(why));
    }
    fn set(&self, s: Status) {
        *self.0.lock().unwrap_or_else(|e| e.into_inner()) = s;
    }
    pub fn start(&self, place: Place, own: &str, channel: &str, source: Source, wake: impl Fn() + Send + 'static) {
        if self.busy() {
            return;
        }
        self.set(Status::Checking);
        let (me, own, channel) = (self.clone(), own.to_owned(), channel.to_owned());
        std::thread::spawn(move || {
            let get = || {
                place.clean();
                if channel == "off" {
                    return Ok(Status::Idle);
                }
                let list = agent().get(&source.list).call().map_err(net)?.body_mut().read_to_string().map_err(net)?;
                let Some(new) = newest(&list, &channel, &own, place.kind, &source.files)? else { return Ok(Status::UpToDate) };
                *me.1.lock().unwrap_or_else(|e| e.into_inner()) = new.notes.clone();
                place.stage(&new, &|have| {
                    me.set(Status::Downloading(new.version.clone(), have, new.size));
                    wake();
                })?;
                Ok(Status::Ready(new.version))
            };
            me.set(get().unwrap_or_else(|e: io::Error| Status::Failed(e.to_string())));
            wake();
        });
    }
}
