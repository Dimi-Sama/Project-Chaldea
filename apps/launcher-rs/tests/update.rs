//! The launcher's own updates, from a small local server: which version is offered, and what happens to the folder.
use fgo_launcher::core::update::{Kind, Place, Source, Status, Updater, Version, brief, newest};
use ring::digest;
use std::{
    fs,
    io::{BufRead, BufReader, Write},
    net::TcpListener,
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

const FILES: &str = "https://example.org/download/";

fn sum(body: &[u8]) -> String {
    digest::digest(&digest::SHA256, body).as_ref().iter().map(|b| format!("{b:02x}")).collect()
}
fn release(version: &str, pre: bool, files: &str, kind: Kind, body: &[u8]) -> String {
    let name = kind.file(version);
    format!(
        r#"{{"tag_name":"v{version}","draft":false,"body":"- **New things.** More.","prerelease":{pre},"assets":[{{"name":"{name}","size":{},"digest":"sha256:{}","browser_download_url":"{files}v{version}/{name}"}}]}}"#,
        body.len(),
        sum(body)
    )
}

#[test]
fn stable_never_gets_a_beta() {
    let one = |v, pre| release(v, pre, FILES, Kind::Zip, b"x");
    /* the last one is a beta that was published as a normal release by mistake */
    let list = format!("[{}]", [one("0.1.3-beta.9", true), one("0.1.10-beta.2", true), one("0.1.9", false), one("0.1.3", false), one("0.2.0-beta.1", false)].join(","));
    let offered = |own, channel| newest(&list, channel, own, Kind::Zip, FILES).unwrap().map(|n| n.version).unwrap_or_default();
    assert_eq!(offered("0.1.3", "stable"), "0.1.9");
    assert_eq!(offered("0.1.3", "beta"), "0.2.0-beta.1");
    assert_eq!(offered("0.1.9", "stable"), "");
    assert_eq!(offered("0.1.10-beta.2", "stable"), "", "nothing older");
    assert_eq!(offered("0.1.9-beta.1", "stable"), "0.1.9");
    let v = |t| Version::parse(t).unwrap();
    assert!(v("0.1.3-beta.9") < v("0.1.3-beta.10") && v("0.1.3-beta.10") < v("0.1.3") && v("0.1.9") < v("0.1.10"));
    assert_eq!(Version::parse("0.1"), None);
    for wrong in [list.replace("example.org", "example.com"), list.replace("sha256:", "md5:"), list.replace("Windows-x64", "PS5-kit")] {
        assert_eq!(newest(&wrong, "beta", "0.1.0", Kind::Zip, FILES).unwrap(), None);
    }
    assert!(newest("<html>", "stable", "0.1.0", Kind::Zip, FILES).is_err());
}

#[test]
fn the_notes_are_short() {
    let text = "# v9\n\nText.\n\n| a | b |\n\n## Fixed\n- **Skills stay.** They were lost: see\n  the next one.\n- The `menu` opens at once. It took long.\n\n  no point\n- PS5: a thumb\n  that rests\n\n## Known\n- Nothing online";
    assert_eq!(brief(text), ["Skills stay", "The menu opens at once", "PS5: a thumb that rests"]);
    assert_eq!(brief(&format!("- {}", "é".repeat(300))), [format!("{}…", "é".repeat(139))]);
    assert_eq!(brief(&"- x\r\n".repeat(20)).len(), 6);
    assert!(brief("").is_empty());
    let own = brief(include_str!("../../../CHANGELOG.md").split("\n## ").nth(1).unwrap());
    assert!(!own.is_empty(), "the newest version says something");
}

struct Folder(PathBuf);
impl Folder {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo update é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        Self(root)
    }
    fn write(&self, files: &[(&str, &str)]) {
        for (name, text) in files {
            let path = self.0.join(name);
            fs::create_dir_all(path.parent().unwrap()).unwrap();
            fs::write(path, text).unwrap();
        }
    }
    fn read(&self, name: &str) -> Option<String> {
        fs::read_to_string(self.0.join(name)).ok()
    }
    fn place(&self) -> Place {
        Place { kind: Kind::Zip, root: self.0.clone(), program: self.0.join("bin/launcher.exe") }
    }
    /// The old version, as the player has it.
    fn installed(name: &str) -> Self {
        let f = Self::new(name);
        f.write(&[
            ("bin/launcher.exe", "launcher 1"),
            ("bin/game.exe", "game 1"),
            ("bin/gone.dll", "only in 1"),
            ("manifest.txt", &manifest(&["bin/launcher.exe", "bin/game.exe", "bin/gone.dll", "../outside.txt", "isolated/config/launcher.cfg"])),
            ("isolated/config/launcher.cfg", "image=x\n"),
            ("isolated/profiles/a/save", "my save"),
            ("share/ps5/kit.txt", "the PS5 kit"),
            ("my notes.txt", "mine"),
        ]);
        f
    }
    fn is(&self, version: &str) {
        for (name, what) in [("bin/launcher.exe", "launcher"), ("bin/game.exe", "game")] {
            assert_eq!(self.read(name).unwrap(), format!("{what} {version}"));
        }
        assert_eq!(self.read("bin/gone.dll").is_some(), version == "1");
        assert_eq!(self.read("bin/sub/fresh.dll").is_some(), version == "2");
        for (name, text) in [("isolated/config/launcher.cfg", "image=x\n"), ("isolated/profiles/a/save", "my save"), ("share/ps5/kit.txt", "the PS5 kit"), ("my notes.txt", "mine")] {
            assert_eq!(self.read(name).as_deref(), Some(text), "{name} belongs to the player");
        }
    }
}
impl Drop for Folder {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn manifest(names: &[&str]) -> String {
    names.iter().fold("commit x\n".into(), |all, n| format!("{all}{}  {n}\n", "a".repeat(64)))
}
fn zip(files: &[(&str, &str)]) -> Vec<u8> {
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    for (name, text) in files {
        zip.start_file(format!("Project Chaldea/{name}"), zip::write::SimpleFileOptions::default()).unwrap();
        zip.write_all(text.as_bytes()).unwrap();
    }
    zip.finish().unwrap().into_inner()
}
fn second() -> Vec<u8> {
    let list = manifest(&["bin/launcher.exe", "bin/game.exe", "bin/sub/fresh.dll"]);
    zip(&[("bin/launcher.exe", "launcher 2"), ("bin/game.exe", "game 2"), ("bin/sub/fresh.dll", "new"), ("manifest.txt", &list)])
}
/// Answers `/list` with a release of `body`, and everything else with `body`, of which `sent` is what really comes.
fn serve(version: &str, pre: bool, body: &[u8], sent: &[u8]) -> Source {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let base = format!("http://{}/", listener.local_addr().unwrap());
    let (list, sent) = (format!("[{}]", release(version, pre, &base, Kind::Zip, body)), sent.to_vec());
    std::thread::spawn(move || {
        for mut stream in listener.incoming().flatten() {
            let head: Vec<String> = BufReader::new(stream.try_clone().unwrap()).lines().map_while(Result::ok).take_while(|l| !l.is_empty()).collect();
            let answer = if head[0].contains("/list") { list.as_bytes() } else { &sent };
            let _ = write!(stream, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", answer.len());
            let _ = stream.write_all(answer);
        }
    });
    Source { list: format!("{base}list"), files: base }
}
fn run(place: &Place, channel: &str, source: Source) -> Status {
    let updater = Updater::default();
    updater.start(place.clone(), "0.1.1", channel, source, || {});
    let start = Instant::now();
    while matches!(updater.status(), Status::Checking | Status::Downloading(..)) {
        assert!(start.elapsed() < Duration::from_secs(20));
        std::thread::sleep(Duration::from_millis(10));
    }
    if matches!(updater.status(), Status::Ready(_)) {
        assert_eq!(updater.notes(), ["New things"]);
    }
    updater.status()
}

#[test]
fn a_new_version_replaces_the_old_one_in_the_same_folder() {
    let f = Folder::installed("whole");
    let outside = f.0.with_file_name("outside.txt");
    fs::write(&outside, "not ours").unwrap();
    let body = second();
    assert_eq!(run(&f.place(), "stable", serve("0.1.2", false, &body, &body)), Status::Ready("0.1.2".into()));
    f.is("1"); /* nothing changes while the launcher runs */
    assert!(f.place().at_start("0.1.1", "stable").unwrap());
    f.is("2");
    assert!(!f.place().at_start("0.1.2", "stable").unwrap(), "only once");
    assert_eq!(run(&f.place(), "off", serve("0.1.3", false, &body, &body)), Status::Idle);
    assert!(!f.0.join(".chaldea-update").exists(), "nothing of the old version is left");
    assert_eq!(fs::read_to_string(&outside).unwrap(), "not ours");
    fs::remove_file(outside).unwrap();
}

#[test]
fn a_bad_download_changes_nothing() {
    let f = Folder::installed("bad");
    let body = second();
    let mut damaged = body.clone();
    damaged[40] ^= 1;
    assert!(matches!(run(&f.place(), "stable", serve("0.1.2", false, &body, &damaged)), Status::Failed(_)));
    assert!(matches!(run(&f.place(), "stable", serve("0.1.2", false, &body, &body[..body.len() / 2])), Status::Failed(_)));
    let empty = zip(&[("readme.txt", "no launcher")]);
    assert!(matches!(run(&f.place(), "stable", serve("0.1.2", false, &empty, &empty)), Status::Failed(_)));
    assert!(!f.place().at_start("0.1.1", "stable").unwrap());
    f.is("1");
}

#[test]
fn a_beta_that_waits_is_dropped_when_the_player_leaves_the_channel() {
    let f = Folder::installed("channel");
    let body = second();
    assert_eq!(run(&f.place(), "stable", serve("0.1.2-beta.1", true, &body, &body)), Status::UpToDate);
    for channel in ["stable", "off"] {
        assert_eq!(run(&f.place(), "beta", serve("0.1.2-beta.1", true, &body, &body)), Status::Ready("0.1.2-beta.1".into()));
        assert!(!f.place().at_start("0.1.1", channel).unwrap());
        f.is("1");
    }
    assert_eq!(run(&f.place(), "beta", serve("0.1.2-beta.1", true, &body, &body)), Status::Ready("0.1.2-beta.1".into()));
    assert!(f.place().at_start("0.1.1", "beta").unwrap());
    f.is("2");
}

/// The computer goes off after any number of files.
#[test]
fn an_update_that_was_cut_short_is_finished_at_the_next_start() {
    let names = ["bin/game.exe", "bin/sub/fresh.dll", "manifest.txt", "bin/launcher.exe"];
    for done in 0..=names.len() {
        let f = Folder::installed(&format!("cut-{done}"));
        let body = second();
        run(&f.place(), "stable", serve("0.1.2", false, &body, &body));
        let work = f.0.join(".chaldea-update");
        fs::create_dir_all(work.join("old")).unwrap();
        let shift = |from: &Path, to: &Path| {
            fs::create_dir_all(to.parent().unwrap()).unwrap();
            fs::rename(from, to).unwrap();
        };
        for (i, name) in names.iter().enumerate().take(done + 1) {
            if f.0.join(name).exists() {
                shift(&f.0.join(name), &work.join("old").join(name));
            }
            if i < done {
                shift(&work.join("new").join(name), &f.0.join(name));
            }
        }
        /* whichever launcher is there, and whatever the channel is now */
        let own = if done == names.len() { "0.1.2" } else { "0.1.1" };
        assert!(f.place().at_start(own, "off").unwrap());
        f.is("2");
    }
}

#[test]
#[cfg(windows)]
fn a_failure_in_the_middle_puts_the_old_files_back() {
    use std::os::windows::fs::OpenOptionsExt;
    let f = Folder::installed("locked");
    let body = second();
    run(&f.place(), "stable", serve("0.1.2", false, &body, &body));
    /* the last file cannot be moved */
    let held = fs::OpenOptions::new().read(true).share_mode(1).open(f.0.join("bin/launcher.exe")).unwrap();
    assert!(f.place().at_start("0.1.1", "stable").is_err());
    drop(held);
    f.is("1");
    assert!(!f.place().at_start("0.1.1", "stable").unwrap());
}

#[test]
#[ignore = "downloads the published version"]
fn the_real_release_is_found_and_unpacked() {
    let f = Folder::new("real");
    let list = Source::default();
    let place = Place { kind: Kind::Zip, root: f.0.clone(), program: f.0.join("bin/fgo-launcher-rs.exe") };
    let updater = Updater::default();
    updater.start(place.clone(), "0.0.1", "stable", list, || {});
    while !matches!(updater.status(), Status::Ready(_) | Status::Failed(_) | Status::UpToDate) {
        std::thread::sleep(Duration::from_millis(100));
    }
    println!("{:?}", updater.status());
    assert!(place.at_start("0.0.1", "stable").unwrap());
    assert!(f.0.join("bin/runtime-diagnostic-boot.exe").is_file());
}
