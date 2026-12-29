//! The launch path against a stand-in process, and the files shared with the game.
use fgo_launcher::core::{
    config::{Config, ImageProblem, Layout, find_image},
    ini::Ini,
    launch::{self, Outcome, Session, Stage, StartError},
    masters::{self, State},
    settings::Settings,
};
use std::{
    fs,
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

struct Place(PathBuf);
impl Place {
    /// A package folder whose name has a space and an accent, with a stand-in runner and game.
    fn new(name: &str, mode: &str) -> (Self, Layout, Config) {
        let root = std::env::temp_dir().join(format!("fgo launcher é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        for d in ["pkg/bin", "pkg/data", "game/App"] {
            fs::create_dir_all(root.join(d)).unwrap();
        }
        let runner = if cfg!(windows) { "runtime-diagnostic-boot.exe" } else { "fgo-arcade-portable" };
        fs::copy(env!("CARGO_BIN_EXE_fgo-stand-in"), root.join("pkg/bin").join(runner)).unwrap();
        let mut image = b"MZ".to_vec();
        image.resize(1024 * 1024 + 2, 0);
        fs::write(root.join("game/App/ago.exe"), image).unwrap();
        fs::write(root.join("game/App/mode.txt"), mode).unwrap();
        fs::create_dir_all(root.join("pkg/share/fsr1")).unwrap();
        fs::write(root.join("pkg/share/fsr1/ffx_fsr1.h"), "").unwrap();
        let layout = Layout::new(&root.join("pkg/bin"), Some(&root.join("pkg/isolated/config/launcher.cfg")));
        let mut cfg = Config::load(&layout).unwrap();
        cfg.image = fgo_launcher::core::config::slashes(&find_image(&root.join("game")).unwrap());
        cfg.sessions = fgo_launcher::core::config::slashes(&root.join("pkg/isolated/sessions/build/boot-p2"));
        cfg.profiles = fgo_launcher::core::config::slashes(&root.join("pkg/isolated/profiles"));
        (Self(root), layout, cfg)
    }
}
impl Drop for Place {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn play(name: &str, mode: &str, set: &Settings) -> (Place, launch::Ended, Vec<Stage>, String, Config) {
    let (place, layout, cfg) = Place::new(name, mode);
    let mut session = Session::start(&cfg, set, &layout).unwrap();
    let (begin, mut stages) = (Instant::now(), vec![session.stage()]);
    let ended = loop {
        let ended = session.poll().cloned();
        if stages.last() != Some(&session.stage()) {
            stages.push(session.stage());
        }
        if let Some(e) = ended {
            break e;
        }
        assert!(begin.elapsed() < Duration::from_secs(30));
        std::thread::sleep(Duration::from_millis(5));
    };
    let env = fs::read_to_string(session.dir().join("seen-env.txt")).unwrap();
    (place, ended, stages, env, cfg)
}

#[test]
fn a_session_is_followed_to_its_clean_end() {
    let set = Settings { target_fps: 120, bloom: false, sound: false, taa: true, shadows: "2048".into(), gpu: "nvidia".into(), ..Default::default() };
    let (_p, ended, stages, env, cfg) = play("ok", "ok", &set);
    assert_eq!((ended.outcome, ended.exit_code), (Outcome::Clean, 0));
    assert_eq!((stages.first(), stages.last()), (Some(&Stage::Starting), Some(&Stage::HandedOver)));
    assert!(stages.is_sorted());
    let output = cfg.sessions.strip_suffix("/build/boot-p2").unwrap();
    for line in ["FGO_HIGH_FPS=120", "FGO_VK_PRESENT=mailbox", "FGO_BLOOM=0", "FGO_AUDIO=off", "FGO_TAA=native", "FGO_SHADOW_RESOLUTION=2048", "FGO_VK_DEVICE=NVIDIA", "FGO_PORTABLE_PLAY=1",
        &format!("FGO_OUTPUT_ROOT={output}"), &format!("FGO_PORTABLE_PROFILES_ROOT={}", cfg.profiles)] {
        assert!(env.lines().any(|l| l == line), "{line} not in\n{env}");
    }
    assert!(!env.contains("FGO_PORTABLE_PROFILE_DIR") && !env.contains("FGO_DEPTH_OF_FIELD"));
    // FSR 1 is read from the package, wherever that is
    assert!(env.lines().any(|l| l.starts_with("FGO_FSR1_DIR=") && l.ends_with("pkg/share/fsr1")), "{env}");
    assert_eq!(launch::last(&cfg).unwrap().outcome, Outcome::Clean);
}

#[test]
fn every_kind_of_end_is_told_apart() {
    for (mode, outcome) in [("nostart", Outcome::StartFailed), ("stopped", Outcome::Stopped), ("exitfault", Outcome::ExitFault), ("inuse", Outcome::SlotInUse), ("crash", Outcome::Crashed)] {
        let (_p, ended, _, _, cfg) = play(mode, mode, &Settings::default());
        assert_eq!(ended.outcome, outcome, "{mode}");
        let last = launch::last(&cfg).unwrap();
        assert_eq!((last.outcome, last.exit_code), (outcome, ended.exit_code), "{mode}");
        if mode == "stopped" {
            assert_eq!(ended.detail, "some_import");
        }
    }
}

#[test]
fn a_game_whose_place_is_taken_is_started_again() {
    let (_p, ended, stages, _, _) = play("taken twice", "taken 2", &Settings::default());
    assert_eq!((ended.outcome, ended.exit_code, stages.last()), (Outcome::Clean, 0, Some(&Stage::HandedOver)));
    assert_eq!(fs::read_to_string(ended.session.join("starts.txt")).unwrap(), "xxx");
    // but not for ever
    let (_p, ended, ..) = play("taken always", "taken 99", &Settings::default());
    assert_eq!((ended.outcome, ended.exit_code), (Outcome::StartFailed, 5));
    assert_eq!(fs::read_to_string(ended.session.join("starts.txt")).unwrap(), "xxxxx");
    assert!(ended.detail.contains("place in memory"));
}

#[test]
fn a_bad_setup_is_refused_before_anything_is_created() {
    let (p, layout, cfg) = Place::new("refuse", "ok");
    let start = |cfg: &Config| Session::start(cfg, &Settings::default(), &layout).err().unwrap();
    assert!(matches!(start(&Config { image: String::new(), ..cfg.clone() }), StartError::Missing("image", _)));
    assert!(matches!(start(&Config { sessions: "C:/elsewhere".into(), ..cfg.clone() }), StartError::BadPath("sessions", _)));
    /* saves inside the game's own folder */
    let inside = p.0.join("game/App/saves").to_string_lossy().replace('\\', "/");
    assert!(matches!(start(&Config { profiles: inside.clone(), ..cfg.clone() }), StartError::BadPath("profiles", _)));
    assert!(!Path::new(&inside).exists() && !Path::new(&cfg.sessions).exists());
}

#[test]
fn the_game_folder_is_recognised() {
    let (p, ..) = Place::new("find", "ok");
    let game = p.0.join("game");
    for path in [game.clone(), game.join("App"), game.join("App/ago.exe")] {
        assert!(find_image(&path).unwrap().ends_with("App/ago.exe"));
    }
    assert_eq!(find_image(&p.0.join("pkg")), Err(ImageProblem::NotFound));
    fs::write(game.join("App/ago.exe"), b"MZ small").unwrap();
    assert_eq!(find_image(&game), Err(ImageProblem::NotTheGame));
}

#[test]
fn saving_keeps_what_the_game_wrote() {
    let (_p, layout, cfg) = Place::new("save", "ok");
    fs::create_dir_all(layout.config.parent().unwrap()).unwrap();
    fs::write(layout.settings(), "; note\n[graphics]\ntargetFps=90\nrenderScale=balanced\n\n[ingame]\nuiScale=125\nfpsOverlay=\"compact\"\n").unwrap();
    let before = Settings::load(&layout.settings()).unwrap();
    assert_eq!((before.target_fps, before.fps_overlay.as_str()), (90, "compact"));
    /* the in-game menu changes a value the launcher did not touch */
    fs::write(layout.settings(), fs::read_to_string(layout.settings()).unwrap().replace("targetFps=90", "targetFps=144")).unwrap();
    let after = Settings { volume: 40, upscaler: "dlss".into(), ..before.clone() };
    after.save(&before, &layout.settings()).unwrap();
    let text = fs::read_to_string(layout.settings()).unwrap();
    assert_eq!(text, "; note\n[graphics]\ntargetFps=144\nrenderScale=balanced\nupscaler=dlss\n\n[ingame]\nuiScale=125\nfpsOverlay=\"compact\"\n\n[audio]\nvolume=40\n");
    /* launcher.cfg: other keys stay */
    fs::write(&layout.config, "# x\nimage=old\nselected=m-0123456789ab\nrenderer=gl\nscaler=fsr1\n").unwrap();
    let next = Config { language: "en".into(), ..cfg.clone() };
    next.save(Some(&cfg), &layout).unwrap();
    let ini = Ini::read(&layout.config).unwrap();
    assert_eq!((ini.get("", "selected"), ini.get("", "language"), ini.get("", "renderer"), ini.get("", "image")), (Some("m-0123456789ab"), Some("en"), Some("vulkan"), Some("old")));
    assert!(Config { profiles: "a\nb".into(), ..cfg.clone() }.save(Some(&cfg), &layout).is_err());
}

#[test]
fn bad_values_fall_back_one_by_one() {
    let s = Settings::from_ini(&Ini::parse("[graphics]\ntargetFps=61\nupscaler=magic\nbloom=0\n[audio]\nvolume=500\nsound=maybe"));
    assert_eq!(s, Settings { bloom: false, ..Default::default() });
}

#[test]
fn dates() {
    assert_eq!(launch::stamp(std::time::UNIX_EPOCH + Duration::from_secs(1_798_059_599)), "20261223-205959");
    assert_eq!(launch::date(11_016), (2000, 2, 29));
}
