//! NVIDIA's and AMD's own upscaler files, fetched from their makers' official GitHub repositories.
//!
//! They are big, and not ours to put under this project's licence, so no package contains them. One fixed version of each
//! is downloaded beside the saves (`<state>/upscalers/<name>`), where updates of the launcher leave it, and only kept when
//! its size and SHA-256 are the ones written here. Without them the game plays the same, with FSR 1 and FSR 2.
use super::{
    config::Config,
    fsr4, game,
    net::{agent, bad, fetch, hash},
};
use std::{
    fs::{self, File},
    io::{self, Seek},
    path::{Path, PathBuf},
    sync::{Arc, Mutex, MutexGuard},
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Dlss,
    Fsr,
}
#[derive(Clone, Debug)]
pub struct Piece {
    pub name: String,
    pub url: String,
    pub size: u64,
    pub sha256: String,
}
/// The files of one kind, and the folder they are kept in.
#[derive(Clone, Debug)]
pub struct Set {
    pub folder: String,
    pub pieces: Vec<Piece>,
    /// The only file that is used and kept, made from the first piece: its name, its size, and how.
    pub made: Option<(&'static str, u64, Make)>,
}
pub type Make = fn(&Path, &Path) -> io::Result<()>;

fn piece(base: &str, name: &str, size: u64, sha256: &str) -> Piece {
    Piece { name: name.into(), url: format!("{base}/{name}"), size, sha256: sha256.into() }
}
impl Kind {
    pub const ALL: [Self; 2] = [Self::Dlss, Self::Fsr];

    /// The upscaler setting this one is for.
    pub fn of(setting: &str) -> Option<Self> {
        match setting {
            "dlss" => Some(Self::Dlss),
            "fsr" => Some(Self::Fsr),
            _ => None,
        }
    }
    pub fn name(self) -> &'static str {
        match self {
            Self::Dlss => "NVIDIA DLSS",
            Self::Fsr if cfg!(windows) => "AMD FSR 4.1 / 3.1",
            Self::Fsr => "AMD FSR 4.1",
        }
    }
    /// Whether this computer could use it.
    pub fn useful(self) -> bool {
        match self {
            Self::Fsr => true,
            Self::Dlss if cfg!(windows) => {
                std::env::var_os("SystemRoot").is_some_and(|root| Path::new(&root).join("System32/nvapi64.dll").is_file())
            }
            Self::Dlss => Path::new("/proc/driver/nvidia/version").exists(),
        }
    }
    /// The one version this launcher knows, at a fixed commit.
    pub fn official(self) -> Set {
        const NVIDIA: &str = "https://raw.githubusercontent.com/NVIDIA/DLSS/9981c6350dc58c0ce21f024fd65e31e851c31689/lib";
        const AMD: &str = "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/7539ae8b6568ad29ed78a753404351daf3b5cca7/Kits/FidelityFX/signedbin";
        match self {
            Self::Dlss if cfg!(windows) => Set {
                folder: "nvidia-dlss-310.9.16".into(),
                pieces: vec![piece(&format!("{NVIDIA}/Windows_x86_64/rel"), "nvngx_dlss.dll", 58_956_912, "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e")],
                made: None,
            },
            Self::Dlss => Set {
                folder: "nvidia-dlss-310.9.16".into(),
                pieces: vec![piece(&format!("{NVIDIA}/Linux_x86_64/rel"), "libnvidia-ngx-dlss.so.310.9.16", 59_481_944, "30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6")],
                made: None,
            },
            Self::Fsr => {
                let upscaler = piece(AMD, "amd_fidelityfx_upscaler_vk.dll", 36_135_696, "4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7");
                let loader = piece(AMD, "amd_fidelityfx_loader_vk.dll", 39_184, "38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9");
                let windows = cfg!(windows);
                Set {
                    folder: "amd-fsr-sdk-2.4.0".into(),
                    pieces: if windows { vec![loader, upscaler] } else { vec![upscaler] },
                    made: (!windows).then_some((fsr4::NAME, fsr4::SIZE, fsr4::make)),
                }
            }
        }
    }
}

fn root(cfg: &Config) -> PathBuf {
    game::state(cfg).join("upscalers")
}
impl Set {
    /// The folder, when every file is there. The contents were checked before each file got its name.
    pub fn ready(&self, cfg: &Config) -> Option<PathBuf> {
        let dir = root(cfg).join(&self.folder);
        let there = |name: &str, size: u64| fs::metadata(dir.join(name)).is_ok_and(|m| m.is_file() && m.len() == size);
        let all = match self.made {
            Some((name, size, _)) => there(name, size),
            None => self.pieces.iter().all(|p| there(&p.name, p.size)),
        };
        all.then_some(dir)
    }
    /// Fetches what is missing or not as it should be. `tell` gets the bytes that are here, and all of them.
    pub fn download(&self, cfg: &Config, tell: &dyn Fn(u64, u64)) -> io::Result<()> {
        let dir = root(cfg).join(&self.folder);
        fs::create_dir_all(&dir)?;
        let (agent, all, mut before) = (agent(), self.pieces.iter().map(|p| p.size).sum(), 0);
        for p in &self.pieces {
            let (file, part) = (dir.join(&p.name), dir.join(format!("{}.part", p.name)));
            tell(before, all);
            if !File::open(&file).and_then(hash).is_ok_and(|sum| sum == p.sha256) {
                let mut new = fetch(&agent, &p.url, p.size, &part, &|have| tell(before + have, all))?;
                new.rewind()?;
                let right = hash(&mut new)? == p.sha256;
                drop(new);
                if !right {
                    fs::remove_file(&part)?;
                    return Err(bad(format!("{} is not the file it should be; it was not kept", p.name)));
                }
                fs::rename(&part, &file)?;
            }
            before += p.size;
        }
        if let Some((name, _, make)) = self.made {
            let source = dir.join(&self.pieces[0].name);
            make(&source, &dir.join(name))?;
            fs::remove_file(source)?;
        }
        Ok(())
    }
}
/// The folder of the files for `kind`, when they are here.
pub fn ready(cfg: &Config, kind: Kind) -> Option<PathBuf> {
    kind.official().ready(cfg)
}
/// `FGO_NO_UPSCALER_DOWNLOADS=1` keeps the launcher from fetching anything for them.
pub fn allowed() -> bool {
    std::env::var_os("FGO_NO_UPSCALER_DOWNLOADS").is_none_or(|v| v != "1")
}

#[derive(Clone, Debug, Default, PartialEq)]
pub enum Status {
    #[default]
    Idle,
    /// Bytes here, and all of them.
    Downloading(Kind, u64, u64),
    Done(Kind),
    Failed(Kind, String),
}
/// One download at a time, in the background.
#[derive(Clone, Default)]
pub struct Fetcher(Arc<Mutex<Status>>);
impl Fetcher {
    fn lock(&self) -> MutexGuard<'_, Status> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }
    pub fn status(&self) -> Status {
        self.lock().clone()
    }
    pub fn busy(&self) -> bool {
        matches!(*self.lock(), Status::Downloading(..))
    }
    pub fn start(&self, cfg: &Config, kind: Kind, set: Set, wake: impl Fn() + Send + 'static) {
        {
            let mut now = self.lock();
            if matches!(*now, Status::Downloading(..)) {
                return;
            }
            *now = Status::Downloading(kind, 0, set.pieces.iter().map(|p| p.size).sum());
        }
        let (me, cfg) = (self.clone(), cfg.clone());
        std::thread::spawn(move || {
            let tell = |s| {
                *me.lock() = s;
                wake();
            };
            let end = set.download(&cfg, &|have, all| tell(Status::Downloading(kind, have, all)));
            tell(end.map_or_else(|e| Status::Failed(kind, e.to_string()), |()| Status::Done(kind)));
        });
    }
}
