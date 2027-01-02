//! Stand-in for the runner: same command line and evidence files, no game. Its behaviour is the name of the file in the
//! image's folder ("mode.txt"), so tests running at once do not share an environment variable.
use std::{env, fs, path::Path, thread::sleep, time::Duration};
fn main() {
    let a: Vec<String> = env::args().collect();
    assert_eq!((a.len(), a[1].as_str(), a[2].as_str()), (6, "portable", "vulkan"));
    let mode = fs::read_to_string(Path::new(&a[3]).with_file_name("mode.txt")).unwrap();
    let session = Path::new(&a[5]);
    let seen: String = env::vars().filter(|(k, _)| k.starts_with("FGO_")).map(|(k, v)| format!("{k}={v}\n")).collect();
    fs::write(session.join("seen-env.txt"), seen).unwrap();
    let report = |text: &str| fs::write(session.join("state/whole-boot.json"), text).unwrap();
    if mode == "nostart" {
        eprintln!("the work image cannot be read");
        std::process::exit(2);
    }
    /* "taken 2": the first two starts find the game's place in memory taken */
    if let Some(times) = mode.strip_prefix("taken ") {
        let file = session.join("starts.txt");
        let before = fs::read_to_string(&file).unwrap_or_default();
        fs::write(&file, format!("{before}x")).unwrap();
        if before.len() < times.parse().unwrap() {
            eprintln!("the game's place in memory is not free");
            std::process::exit(5);
        }
    }
    for line in ["portable.startup stage=runtime-create", "guest stream: stand-in", "portable.startup stage=guest-enter", "portable.startup stage=loading-screen pass=3"] {
        eprintln!("{line}");
        sleep(Duration::from_millis(60));
    }
    /* FGO_STAND_IN_MS: how long the "game" stays open (window tests) */
    sleep(Duration::from_millis(env::var("FGO_STAND_IN_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(0)));
    match mode.as_str() {
        mode if mode == "ok" || mode.starts_with("taken") => report(r#"{"failureSymbol":"","loopPasses":3}"#),
        "stopped" => {
            report(r#"{"failureSymbol":"some_import"}"#);
            std::process::exit(1)
        }
        "exitfault" => {
            report(r#"{"failureSymbol":""}"#);
            std::process::exit(1)
        }
        "exitfault-log" => {
            let home = env::var("HOME").or_else(|_| env::var("USERPROFILE")).unwrap_or_default();
            for i in 1..=25 {
                eprintln!("diag line {i}: opening {home}/game/file-{i}");
            }
            report(r#"{"failureSymbol":""}"#);
            std::process::exit(1)
        }
        "inuse" => {
            eprintln!("profile slot in use: another process holds the lock");
            std::process::exit(4)
        }
        "crash" => std::process::exit(-1_073_741_819),
        other => panic!("mode {other}"),
    }
}
