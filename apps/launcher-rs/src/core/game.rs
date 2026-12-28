//! The player's own copy of the game, made ready to play: unpacked when it comes as an archive, then recompiled for this
//! computer (`apps/recomp-rs`). The copy they give is only read. Everything made here is beside the saves:
//! `<state>/game` (an unpacked archive) and `<state>/game-code/<build>` (the recompiled program).
use super::{
    config::{Config, ImageProblem, Layout, clean, find_image},
    english::Build,
};
use fgo_recomp::compile::{self, Step};
use std::{
    fs::{self, File},
    io::{self, Read, Write},
    path::{Component, Path, PathBuf},
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, AtomicU64, Ordering},
    },
};

#[derive(Clone, Debug, PartialEq)]
pub enum Problem {
    /// No ago.exe in what was given.
    NoGame,
    /// Another build than 11.51.
    OtherBuild,
    /// Version 11.51 by its header, but not the original program.
    Modified,
    Password,
    Space { need: u64, free: u64 },
    Cancelled,
    Other(String),
}
impl From<io::Error> for Problem {
    fn from(e: io::Error) -> Self {
        Self::Other(e.to_string())
    }
}

#[derive(Clone, Debug, PartialEq, Default)]
pub enum Status {
    #[default]
    Idle,
    /// Bytes unpacked, of how many.
    Unpacking(u64, u64),
    Checking,
    /// Parts compiled, of how many.
    Compiling(usize, usize),
    Linking,
    Ready,
    Failed(Problem),
}

/// The compiler that comes with the package. A runtime built by a developer has the game inside and no compiler beside it.
fn tools(layout: &Layout) -> Option<PathBuf> {
    let dir = clean(&layout.bin.join("../share/recomp"));
    dir.is_dir().then_some(dir)
}
pub(super) fn state(cfg: &Config) -> PathBuf {
    Path::new(&cfg.profiles).parent().unwrap_or(Path::new(&cfg.profiles)).to_owned()
}
/// The recompiled game for this version of the launcher; None when the runtime needs none.
pub fn code(cfg: &Config, layout: &Layout) -> Option<PathBuf> {
    tools(layout).map(|_| state(cfg).join("game-code").join(compile::build_id()).join(compile::LIBRARY))
}
pub fn prepared(cfg: &Config, layout: &Layout) -> bool {
    code(cfg, layout).is_none_or(|p| p.is_file())
}

pub fn is_archive(path: &Path) -> bool {
    path.extension().is_some_and(|e| ["zip", "rar", "7z"].iter().any(|k| e.eq_ignore_ascii_case(k)))
}

/// One preparation at a time, in the background.
#[derive(Default)]
pub struct Preparer {
    shared: Arc<Mutex<Status>>,
    found: Arc<Mutex<Option<PathBuf>>>,
    cancel: Arc<AtomicBool>,
}
impl Preparer {
    pub fn status(&self) -> Status {
        self.shared.lock().unwrap().clone()
    }
    pub fn busy(&self) -> bool {
        !matches!(self.status(), Status::Idle | Status::Ready | Status::Failed(_))
    }
    pub fn cancel(&self) {
        self.cancel.store(true, Ordering::Relaxed);
    }
    /// The program of a freshly unpacked game, once.
    pub fn found(&self) -> Option<PathBuf> {
        self.found.lock().unwrap().take()
    }
    /// `source`: an archive, or the ago.exe of a game folder.
    pub fn start(&self, source: &Path, cfg: &Config, layout: &Layout, changed: impl Fn() + Send + Sync + 'static) {
        if self.busy() {
            return;
        }
        self.cancel.store(false, Ordering::Relaxed);
        *self.shared.lock().unwrap() = Status::Checking;
        let (shared, found, cancel) = (self.shared.clone(), self.found.clone(), self.cancel.clone());
        let (source, cfg, layout) = (source.to_owned(), cfg.clone(), layout.clone());
        std::thread::spawn(move || {
            let tell = |s: Status| {
                *shared.lock().unwrap() = s;
                changed();
            };
            let work = || {
                prepare(&source, &cfg, &layout, &tell, &|image| *found.lock().unwrap() = Some(image.to_owned()), &cancel)
            };
            /* a bug in a decoder must not leave the launcher waiting for ever */
            let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(work)).unwrap_or_else(|_| Err(Problem::Other("unexpected error while preparing the game".into())));
            tell(match result {
                Ok(()) => Status::Ready,
                Err(p) => Status::Failed(p),
            });
        });
    }
}

/// Everything, in the calling thread.
pub fn prepare(source: &Path, cfg: &Config, layout: &Layout, tell: &(dyn Fn(Status) + Sync), found: &dyn Fn(&Path), cancel: &AtomicBool) -> Result<(), Problem> {
    let image = if is_archive(source) {
        let image = unpack(source, &state(cfg).join("game"), tell, cancel)?;
        found(&image);
        image
    } else {
        image_in(source)?
    };
    tell(Status::Checking);
    if Build::of(&image) == Build::Other {
        return Err(Problem::OtherBuild);
    }
    let (Some(out), Some(tools)) = (code(cfg, layout), tools(layout)) else { return Ok(()) };
    if out.is_file() {
        return Ok(());
    }
    let map = compile::game_map().map_err(Problem::Other)?;
    if !fgo_recomp::image::Image::parse(fs::read(&image)?).is_ok_and(|i| i.sha256() == map.image_sha256) {
        return Err(Problem::Modified);
    }
    let folder = state(cfg).join("game-code");
    let need = 1 << 30;
    let free = free_space(&folder)?;
    if free < need {
        return Err(Problem::Space { need, free });
    }
    let step = |s: Step| {
        tell(match s {
            Step::Checking => Status::Checking,
            Step::Compiling { done, total } => Status::Compiling(done, total),
            Step::Linking => Status::Linking,
        })
    };
    compile::prepare(&image, &tools, &folder.join("work"), &out, &step, cancel).map_err(|e| if e == compile::CANCELLED { Problem::Cancelled } else { Problem::Other(e) })?;
    /* the code made for older versions of the launcher */
    for old in fs::read_dir(&folder)?.flatten().filter(|d| Some(d.path().as_path()) != out.parent()) {
        let _ = fs::remove_dir_all(old.path());
    }
    Ok(())
}

fn image_in(path: &Path) -> Result<PathBuf, Problem> {
    find_image(path).map_err(|e| match e {
        ImageProblem::NotFound | ImageProblem::NotTheGame => Problem::NoGame,
        ImageProblem::Unreadable => Problem::Other("ago.exe cannot be read".into()),
    })
}

/// Free bytes on the disk that holds `path`, which need not exist yet.
fn free_space(path: &Path) -> io::Result<u64> {
    let mut at = path;
    while !at.exists() {
        at = at.parent().ok_or(io::ErrorKind::NotFound)?;
    }
    fs4::available_space(at)
}

/// A name inside an archive as a path that stays inside the folder; None for one that would not.
fn inside(name: &str) -> Option<PathBuf> {
    let name = name.replace('\\', "/");
    let path = Path::new(&name);
    /* ':' would name a drive or an alternate stream on Windows */
    let plain = path.components().all(|c| matches!(c, Component::Normal(_) | Component::CurDir)) && !name.contains([':', '\0']);
    (plain && path.components().any(|c| matches!(c, Component::Normal(_)))).then(|| path.components().filter(|c| matches!(c, Component::Normal(_))).collect())
}

struct Progress<'a> {
    done: AtomicU64,
    told: AtomicU64,
    total: u64,
    tell: &'a (dyn Fn(Status) + Sync),
    cancel: &'a AtomicBool,
}
impl Progress<'_> {
    fn add(&self, bytes: u64) -> Result<(), Problem> {
        if self.cancel.load(Ordering::Relaxed) {
            return Err(Problem::Cancelled);
        }
        let done = self.done.fetch_add(bytes, Ordering::Relaxed) + bytes;
        if done - self.told.load(Ordering::Relaxed) >= 32 << 20 || done == self.total {
            self.told.store(done, Ordering::Relaxed);
            (self.tell)(Status::Unpacking(done.min(self.total), self.total));
        }
        Ok(())
    }
    fn copy(&self, from: &mut dyn Read, to: &Path) -> Result<(), Problem> {
        fs::create_dir_all(to.parent().unwrap_or(to))?;
        let (mut file, mut buffer) = (File::create(to)?, vec![0u8; 1 << 18]);
        loop {
            let n = from.read(&mut buffer)?;
            if n == 0 {
                return Ok(());
            }
            file.write_all(&buffer[..n])?;
            self.add(n as u64)?;
        }
    }
}

/// Unpacks the archive into `to` (whole or not at all) and returns its ago.exe. The archive is kept.
fn unpack(archive: &Path, to: &Path, tell: &(dyn Fn(Status) + Sync), cancel: &AtomicBool) -> Result<PathBuf, Problem> {
    let kind = archive.extension().unwrap_or_default().to_ascii_lowercase();
    let mut list = match kind.to_str() {
        Some("zip") => list_zip(archive)?,
        Some("rar") => list_rar(archive)?,
        _ => list_7z(archive)?,
    };
    list.retain(|(name, _)| inside(name).is_some());
    if !list.iter().any(|(name, _)| name.rsplit(['/', '\\']).next().is_some_and(|n| n.eq_ignore_ascii_case("ago.exe"))) {
        return Err(Problem::NoGame);
    }
    let total: u64 = list.iter().map(|(_, size)| size).sum();
    let (need, free) = (total + (2 << 30), free_space(to)?);
    if free < need {
        return Err(Problem::Space { need, free });
    }
    let part = to.with_extension("unpacking");
    if part.exists() {
        fs::remove_dir_all(&part)?;
    }
    fs::create_dir_all(&part)?;
    let progress = Progress { done: 0.into(), told: 0.into(), total, tell, cancel };
    tell(Status::Unpacking(0, total));
    let result = match kind.to_str() {
        Some("zip") => unpack_zip(archive, &part, &progress),
        Some("rar") => unpack_rar(archive, &part, &progress),
        _ => unpack_7z(archive, &part, &progress),
    }
    .and_then(|()| image_in(&part))
    .and_then(|image| if Build::of(&image) == Build::Other { Err(Problem::OtherBuild) } else { Ok(image) });
    let image = match result {
        Ok(image) => image,
        Err(e) => {
            let _ = fs::remove_dir_all(&part);
            return Err(e);
        }
    };
    /* a game unpacked before stays where it is */
    let mut place = to.to_owned();
    for n in 2.. {
        if !place.exists() {
            break;
        }
        place = to.with_file_name(format!("game-{n}"));
    }
    let relative = image.strip_prefix(clean(&part)).map_err(|e| Problem::Other(e.to_string()))?.to_owned();
    fs::rename(&part, &place)?;
    Ok(clean(&place.join(relative)))
}

type Listing = Vec<(String, u64)>;

fn zip_error(e: zip::result::ZipError) -> Problem {
    match e {
        zip::result::ZipError::UnsupportedArchive(why) if why.to_lowercase().contains("password") => Problem::Password,
        e => Problem::Other(e.to_string()),
    }
}
fn list_zip(path: &Path) -> Result<Listing, Problem> {
    let mut zip = zip::ZipArchive::new(io::BufReader::new(File::open(path)?)).map_err(zip_error)?;
    let mut list = Vec::with_capacity(zip.len());
    for i in 0..zip.len() {
        let e = zip.by_index_raw(i).map_err(zip_error)?;
        if e.encrypted() {
            return Err(Problem::Password);
        }
        if !e.is_dir() {
            list.push((e.name().to_owned(), e.size()));
        }
    }
    Ok(list)
}
fn unpack_zip(path: &Path, to: &Path, progress: &Progress) -> Result<(), Problem> {
    let mut zip = zip::ZipArchive::new(io::BufReader::new(File::open(path)?)).map_err(zip_error)?;
    for i in 0..zip.len() {
        let mut e = zip.by_index(i).map_err(zip_error)?;
        if let Some(name) = inside(e.name()).filter(|_| !e.is_dir() && !e.is_symlink()) {
            progress.copy(&mut e, &to.join(name))?;
        }
    }
    Ok(())
}

fn rar_error(e: unrar::error::UnrarError) -> Problem {
    use unrar::error::Code;
    match e.code {
        Code::MissingPassword | Code::BadPassword => Problem::Password,
        _ => Problem::Other(format!("rar: {e}")),
    }
}
fn list_rar(path: &Path) -> Result<Listing, Problem> {
    let mut list = Vec::new();
    for e in unrar::Archive::new(path).as_first_part().open_for_listing().map_err(rar_error)? {
        let e = e.map_err(rar_error)?;
        if e.is_encrypted() {
            return Err(Problem::Password);
        }
        if e.is_file() {
            list.push((e.filename.to_string_lossy().into_owned(), e.unpacked_size));
        }
    }
    Ok(list)
}
fn unpack_rar(path: &Path, to: &Path, progress: &Progress) -> Result<(), Problem> {
    let mut archive = unrar::Archive::new(path).as_first_part().open_for_processing().map_err(rar_error)?;
    while let Some(header) = archive.read_header().map_err(rar_error)? {
        let size = header.entry().unpacked_size;
        archive = match inside(&header.entry().filename.to_string_lossy()).filter(|_| header.entry().is_file()) {
            Some(name) => {
                let place = to.join(name);
                fs::create_dir_all(place.parent().unwrap_or(to))?;
                let next = header.extract_to(&place).map_err(rar_error)?;
                /* the library follows links stored in an archive; the game has none */
                if fs::symlink_metadata(&place)?.file_type().is_symlink() {
                    return Err(Problem::Other("the archive contains links".into()));
                }
                progress.add(size)?;
                next
            }
            None => header.skip().map_err(rar_error)?,
        };
    }
    Ok(())
}

fn seven_error(e: sevenz_rust2::Error) -> Problem {
    match e {
        sevenz_rust2::Error::PasswordRequired | sevenz_rust2::Error::MaybeBadPassword(_) => Problem::Password,
        e => Problem::Other(format!("7z: {e}")),
    }
}
fn list_7z(path: &Path) -> Result<Listing, Problem> {
    let archive = sevenz_rust2::Archive::open(path).map_err(seven_error)?;
    Ok(archive.files.iter().filter(|f| !f.is_directory()).map(|f| (f.name().to_owned(), f.size())).collect())
}
fn unpack_7z(path: &Path, to: &Path, progress: &Progress) -> Result<(), Problem> {
    let mut problem = None;
    let mut reader = sevenz_rust2::ArchiveReader::open(path, sevenz_rust2::Password::empty()).map_err(seven_error)?;
    reader
        .for_each_entries(|entry, data| {
            let result = match inside(entry.name()).filter(|_| !entry.is_directory()) {
                Some(name) => progress.copy(data, &to.join(name)),
                /* files packed together follow each other: read past this one */
                None => io::copy(data, &mut io::sink()).map(|_| ()).map_err(Problem::from),
            };
            problem = result.err();
            Ok(problem.is_none())
        })
        .map_err(seven_error)?;
    problem.map_or(Ok(()), Err)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_in_an_archive_stay_inside_the_folder() {
        assert_eq!(inside("FGO\\App\\ago.exe"), Some("FGO/App/ago.exe".into()));
        assert_eq!(inside("./a/b"), Some("a/b".into()));
        for bad in ["../a", "a/../../b", "/etc/x", "C:/x", "C:x", "\\\\server\\x", "a:stream", "", "."] {
            assert_eq!(inside(bad), None, "{bad}");
        }
    }
}
