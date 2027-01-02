//! Prepared and played by another launcher: what it reads on our output, and where everything is written.
use fgo_launcher::core::{
    game::{Problem, Status},
    hosted::{Extras, progress, refusal},
    ini::Ini,
    settings::Settings,
};
use std::{
    fs,
    path::{Path, PathBuf},
    process::Command,
};

fn program(stamp: u32) -> Vec<u8> {
    let mut b = vec![0u8; 1024 * 1024 + 2];
    for (at, v) in [(0, 0x5a4d), (0x3c, 0x80), (0x80, 0x4550), (0x88, stamp), (0x80 + 24 + 56, 0x0203_9000u32)] {
        b[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
    b
}
const V1151: u32 = 0x65C5_AF1E;

struct Place(PathBuf);
impl Place {
    fn new(name: &str, stamp: u32, mode: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo hosted é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        for d in ["pkg/bin", "pkg/data", "copy/App", "their data"] {
            fs::create_dir_all(root.join(d)).unwrap();
        }
        let (runner, exe) = if cfg!(windows) { ("runtime-diagnostic-boot.exe", "launcher.exe") } else { ("fgo-arcade-portable", "launcher") };
        fs::copy(env!("CARGO_BIN_EXE_fgo-stand-in"), root.join("pkg/bin").join(runner)).unwrap();
        fs::copy(env!("CARGO_BIN_EXE_fgo-launcher-rs"), root.join("pkg/bin").join(exe)).unwrap();
        fs::write(root.join("copy/App/ago.exe"), program(stamp)).unwrap();
        fs::write(root.join("copy/App/mode.txt"), mode).unwrap();
        Self(root)
    }
    /// Whether it succeeded, and the lines it printed.
    fn run(&self, args: &[&str]) -> (bool, Vec<String>) {
        let exe = self.0.join("pkg/bin").join(if cfg!(windows) { "launcher.exe" } else { "launcher" });
        let out = Command::new(exe).args(args).env("RECOMPLAUNCHER", "1").env("RECOMPLAUNCHER_DATA", self.0.join("their data")).env("FGO_NO_UPSCALER_DOWNLOADS", "1").output().unwrap();
        (out.status.success(), String::from_utf8(out.stdout).unwrap().lines().map(str::to_owned).collect())
    }
    fn prepare(&self, copy: &Path) -> (bool, Vec<String>) {
        self.run(&["--prepare", &format!("--game={}", copy.display())])
    }
    fn files(&self, at: &str) -> Vec<String> {
        let mut names: Vec<_> = fs::read_dir(self.0.join(at)).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        names.sort();
        names
    }
}
impl Drop for Place {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

#[test]
fn a_copy_is_prepared_then_played_in_their_folder_only() {
    let p = Place::new("ok", V1151, "ok");
    let (good, said) = p.prepare(&p.0.join("copy"));
    assert!(good && said.last().unwrap() == "progress 1 Already built", "{said:?}"); /* this package has the game inside */
    assert!(p.0.join("their data/game-code/ready").is_file());
    /* again without the copy: the one used before */
    assert_eq!(p.run(&["--prepare"]).1.last().unwrap(), "progress 1 Already built");
    let (good, said) = p.run(&["--play"]);
    assert!(good, "{said:?}");
    assert_eq!(p.files("pkg"), ["bin", "data"], "something was written beside the program");
    assert_eq!(p.files("copy/App"), ["ago.exe", "mode.txt"], "something was written in the player's copy");
    assert_eq!(p.files("their data"), ["config", "game-code", "profiles", "sessions"]);
}

#[test]
fn a_wrong_copy_is_said_for_its_row() {
    let p = Place::new("wrong", 0x1234, "ok");
    for (copy, why) in [("copy", "wrong-input game This is not game version"), ("pkg", "wrong-input game No ago.exe"), ("missing.zip", "wrong-input game No ago.exe")] {
        let (good, said) = p.prepare(&p.0.join(copy));
        assert!(!good && said.last().unwrap().starts_with(why), "{copy}: {said:?}");
    }
    assert!(!p.0.join("their data/game-code/ready").exists());
    let (good, said) = p.run(&["--play"]);
    assert!(!good && said.len() == 1, "{said:?}");
}

#[test]
fn a_crash_is_not_a_success() {
    let p = Place::new("crash", V1151, "crash");
    assert!(p.prepare(&p.0.join("copy")).0);
    let (good, said) = p.run(&["--play"]);
    assert!(!good && said.first().unwrap().contains("The game crashed"), "{said:?}");
    assert!(said.iter().any(|l| l.starts_with("Session folder: ")), "{said:?}");
}

#[test]
fn an_exit_fault_prints_exit_code_session_and_redacted_stderr() {
    let p = Place::new("exitfault-log", V1151, "exitfault-log");
    assert!(p.prepare(&p.0.join("copy")).0);
    let fake_home = p.0.join("fake-home");
    let fake_home_str = fake_home.to_string_lossy().into_owned();
    let exe = p.0.join("pkg/bin").join(if cfg!(windows) { "launcher.exe" } else { "launcher" });
    let out = Command::new(exe)
        .args(["--play"])
        .env("RECOMPLAUNCHER", "1")
        .env("RECOMPLAUNCHER_DATA", p.0.join("their data"))
        .env("FGO_NO_UPSCALER_DOWNLOADS", "1")
        .env("HOME", &fake_home)
        .env("USERPROFILE", &fake_home)
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(1));
    let stdout = String::from_utf8(out.stdout).unwrap();
    let lines: Vec<&str> = stdout.lines().collect();
    assert!(lines[0].contains("without naming a failed step") && lines[0].contains("exit code 1"), "{lines:?}");
    assert!(lines.iter().any(|l| l.starts_with("Session folder: ") && l.contains("portable-play-")), "{lines:?}");
    assert!(!stdout.contains(&fake_home_str), "home path leaked in:\n{stdout}");
    assert!(!stdout.contains(&fake_home_str.replace('\\', "/")), "home path (/) leaked in:\n{stdout}");
    let stderr_at = lines.iter().position(|l| *l == "Last lines of stderr.txt:").expect("missing stderr header");
    let tail = &lines[stderr_at + 1..];
    assert_eq!(tail.len(), 20, "{tail:?}");
    assert!(tail.iter().any(|l| l.contains("~/game/file-25")), "{tail:?}");
    assert!(!tail.iter().any(|l| l.contains("diag line 1:")), "{tail:?}");
    assert!(tail.join("\n").len() <= 4096);
}

#[test]
fn nothing_is_downloaded_or_accepted_for_the_player() {
    let read = |a: &[&str]| Extras::read(&a.iter().map(|a| a.to_string()).collect::<Vec<_>>());
    assert_eq!(read(&["--prepare"]), Ok(Extras::default()));
    assert!(read(&["--prepare", "--with-dlss"]).is_err());
    let all = Extras { english: true, fsr: true, dlss: true };
    /* the ticks of their setup screen give what is asked for here, and only NVIDIA's has a licence to accept */
    let text = fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../packaging/recomplauncher/recomplauncher.json")).unwrap();
    let file: serde_json::Value = serde_json::from_str(&text).unwrap();
    let mut args = vec![];
    for o in file["prepare"]["options"].as_array().unwrap() {
        let own: Vec<&str> = o["args"].as_array().unwrap().iter().map(|a| a.as_str().unwrap()).collect();
        assert_eq!(o["license"].is_object(), own.contains(&"--accept-nvidia-license"));
        args.extend(own);
    }
    assert_eq!(read(&args), Ok(all));
}

#[test]
fn progress_only_goes_forward() {
    let steps = [Status::Unpacking(0, 0), Status::Unpacking(5 << 20, 10 << 20), Status::Checking, Status::Compiling(0, 267), Status::Compiling(200, 267), Status::Compiling(267, 267), Status::Linking, Status::Ready];
    let parts: Vec<f64> = steps.iter().map(|s| progress(s).unwrap().0).collect();
    assert!(parts.is_sorted() && parts[0] == 0.0 && parts[7] == 1.0, "{parts:?}");
    assert!(!refusal(&Problem::Other("two\nlines".into())).contains('\n'));
}

/// The file for the other launcher names what this one really reads.
#[test]
fn their_file_matches_our_settings() {
    let text = fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../packaging/recomplauncher/recomplauncher.json")).unwrap();
    let file: serde_json::Value = serde_json::from_str(&text).unwrap();
    let mut tried = 0;
    for s in file["settings"].as_array().unwrap().iter().filter(|s| s["in"] != "launcher") {
        let default = s["defaults"].as_object().unwrap();
        let with = |values: &serde_json::Map<String, serde_json::Value>| {
            let mut ini = Ini::default();
            for (key, v) in values {
                let (section, key) = key.split_once('/').unwrap();
                ini.set(section, key, v.as_str().unwrap());
            }
            Settings::from_ini(&ini)
        };
        assert_eq!(with(default), Settings::default(), "{}: another default", s["id"]);
        for c in s["choices"].as_array().into_iter().flatten() {
            let set = c["set"].as_object().unwrap();
            assert_eq!(set == default, with(set) == Settings::default(), "{} {}: not read", s["id"], c["label"]);
            tried += 1;
        }
    }
    assert!(tried > 15);
}
