//! The English pack updater against a small local server: owned files, a throwaway release key.
use base64::{Engine, prelude::BASE64_STANDARD};
use fgo_launcher::core::{
    config::{Config, Layout, slashes},
    english::{self, Build, Source, Status, update},
    launch,
    settings::Settings,
};
use ring::{
    digest,
    rand::SystemRandom,
    signature::{ECDSA_P256_SHA256_FIXED_SIGNING, EcdsaKeyPair, KeyPair},
};
use std::{
    collections::HashMap,
    fs,
    io::{BufRead, BufReader, Cursor, Write},
    net::TcpListener,
    path::{Path, PathBuf},
    sync::{
        Arc, Mutex,
        atomic::{AtomicU64, Ordering},
    },
};

fn sha(b: &[u8]) -> String {
    digest::digest(&digest::SHA256, b).as_ref().iter().map(|b| format!("{b:02x}")).collect()
}
fn image(stamp: u32, size: u32) -> Vec<u8> {
    let mut v = vec![0u8; 4096];
    v[..2].copy_from_slice(b"MZ");
    v[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
    v[0x80..0x84].copy_from_slice(b"PE\0\0");
    v[0x88..0x8c].copy_from_slice(&stamp.to_le_bytes());
    v[0xd0..0xd4].copy_from_slice(&size.to_le_bytes());
    v
}

struct Server {
    base: String,
    files: Arc<Mutex<HashMap<String, Vec<u8>>>>,
    /// Bytes of zip sent since the last look.
    sent: Arc<AtomicU64>,
    /// Ends a zip answer after this many bytes (0 = never).
    cut: Arc<AtomicU64>,
}
impl Server {
    fn new() -> Self {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let base = format!("http://{}", listener.local_addr().unwrap());
        let me = Self { base, files: Arc::default(), sent: Arc::default(), cut: Arc::default() };
        let (files, sent, cut) = (me.files.clone(), me.sent.clone(), me.cut.clone());
        std::thread::spawn(move || {
            for stream in listener.incoming() {
                let Ok(mut stream) = stream else { return };
                let mut lines = BufReader::new(stream.try_clone().unwrap()).lines();
                let path = lines.next().unwrap().unwrap().split(' ').nth(1).unwrap().to_owned();
                let mut range = None;
                for line in lines.map_while(Result::ok).take_while(|l| !l.is_empty()) {
                    if let Some(r) = line.to_lowercase().strip_prefix("range: bytes=") {
                        let (a, b) = r.split_once('-').unwrap();
                        range = Some((a.parse::<usize>().unwrap(), b.parse::<usize>().ok()));
                    }
                }
                let Some(data) = files.lock().unwrap().get(&path).cloned() else {
                    let _ = write!(stream, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    continue;
                };
                let (code, body) = match range {
                    Some((a, b)) => ("206 Partial Content", &data[a..b.map_or(data.len(), |b| b + 1).min(data.len())]),
                    None => ("200 OK", &data[..]),
                };
                let _ = write!(stream, "HTTP/1.1 {code}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
                let limit = if path.ends_with(".zip") && range.is_some_and(|r| r.1.is_none()) { cut.swap(0, Ordering::SeqCst) as usize } else { 0 };
                let body = if limit > 0 { &body[..limit.min(body.len())] } else { body };
                if path.ends_with(".zip") {
                    sent.fetch_add(body.len() as u64, Ordering::SeqCst);
                }
                let _ = stream.write_all(body);
            }
        });
        me
    }
}

struct Rig {
    root: PathBuf,
    cfg: Config,
    layout: Layout,
    server: Server,
    key: EcdsaKeyPair,
    source: Source,
}
impl Rig {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo english é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("game/App")).unwrap();
        fs::write(root.join("game/App/ago.exe"), image(0x65C5_AF1E, 0x0203_9000)).unwrap();
        let layout = Layout::new(&root.join("pkg/bin"), Some(&root.join("pkg/isolated/config/launcher.cfg")));
        let mut cfg = Config::default_for(&layout);
        cfg.image = slashes(&root.join("game/App/ago.exe"));
        cfg.profiles = slashes(&root.join("pkg/isolated/profiles"));
        cfg.language = "en".into();
        let random = SystemRandom::new();
        let key = EcdsaKeyPair::generate_pkcs8(&ECDSA_P256_SHA256_FIXED_SIGNING, &random).unwrap();
        let key = EcdsaKeyPair::from_pkcs8(&ECDSA_P256_SHA256_FIXED_SIGNING, key.as_ref(), &random).unwrap();
        let server = Server::new();
        let source = Source { latest: format!("{}/latest", server.base), keys: vec![key.public_key().as_ref().to_vec()] };
        Self { root, cfg, layout, server, key, source }
    }
    /// A release holding `text` for 11.51, an unrelated file and the English set of 11.00.
    fn release(&self, version: &str, text: &str, sign: bool) {
        let big: Vec<u8> = (0..300_000u32).flat_map(|i| i.wrapping_mul(2_654_435_761).to_le_bytes()).collect();
        let list: Vec<(&str, &[u8])> = vec![
            ("App\\Localization\\en-fgoac\\executable-text.json", b"[]"),
            ("App\\Localization\\en-fgoac\\rom\\message\\one.txt", text.as_bytes()),
            ("App\\Localization\\en-fgoac\\rom\\sprite\\two.farc", &big),
            ("App\\zh\\rom\\message\\one.txt", b"for 11.00"),
            ("App\\FGOAC_Launcher.ps1", b"not ours"),
        ];
        self.publish(version, &list, sign);
    }
    fn publish(&self, version: &str, list: &[(&str, &[u8])], sign: bool) {
        let mut zip = zip::ZipWriter::new(Cursor::new(Vec::new()));
        let plain = zip::write::SimpleFileOptions::default();
        let sums: serde_json::Map<_, _> = list.iter().map(|(n, b)| ((*n).to_owned(), sha(b).into())).collect();
        for (name, body) in list {
            zip.start_file(format!("payload/{}", name.replace('\\', "/")), plain).unwrap();
            zip.write_all(body).unwrap();
        }
        zip.start_file("manifest.json", plain).unwrap();
        zip.write_all(format!("\u{feff}{}", serde_json::json!({"version": version, "files": sums})).as_bytes()).unwrap();
        let zip = zip.finish().unwrap().into_inner();
        let statement = format!("FGOAC-scooby {version} {}", if sign { sha(&zip) } else { sha(b"another file") });
        let sig = BASE64_STANDARD.encode(self.key.sign(&SystemRandom::new(), statement.as_bytes()).unwrap());
        let link = |n: &str| format!("{}/{version}/{n}", self.server.base);
        let name = format!("FGOAC-scooby-v{version}.zip");
        let latest = serde_json::json!({"tag_name": format!("v{version}"), "assets": [
            {"name": name, "size": zip.len(), "browser_download_url": link("a.zip")},
            {"name": format!("{name}.sig"), "size": sig.len(), "browser_download_url": link("a.sig")}]});
        let mut files = self.server.files.lock().unwrap();
        files.insert("/latest".into(), latest.to_string().into_bytes());
        files.insert(format!("/{version}/a.zip"), zip);
        files.insert(format!("/{version}/a.sig"), sig.into_bytes());
    }
    fn update(&self) -> std::io::Result<Status> {
        update(&self.cfg, &self.source, false, &|_| {})
    }
    fn text(&self) -> String {
        fs::read_to_string(english::installed(&self.cfg).unwrap().join("rom/message/one.txt")).unwrap()
    }
    fn sent(&self) -> u64 {
        self.server.sent.swap(0, Ordering::SeqCst)
    }
}
impl Drop for Rig {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.root);
    }
}

#[test]
fn the_project_s_own_signature_is_accepted_and_nothing_else() {
    let keys = Source::default().keys;
    assert_eq!(keys.iter().map(Vec::len).collect::<Vec<_>>(), [65, 65]);
    /* release 1.3.0 as published */
    let sum = "9fb87f2e396cb73e5d78c01af3aaf270949e74c0bb91faec581e241f146a6814";
    let sig = "ddAgTdxDEUT0qFV185McG846/xncDL9W0Av6wtaZtfPGU6Tcteh3WJfqyEEQx4PJll7QFAkdts7uXsHkYgj3Gg==";
    assert!(english::signed(&keys, "1.3.0", sum, sig));
    assert!(!english::signed(&keys, "1.3.1", sum, sig));
    assert!(!english::signed(&keys, "1.3.0", &sum.replace('9', "8"), sig));
    assert!(!english::signed(&keys, "1.3.0", sum, ""));
}

#[test]
fn a_new_pack_is_installed_beside_the_saves_and_used() {
    let r = Rig::new("install");
    assert!(!english::available(&r.cfg));
    r.release("1.0.0", "one", true);
    assert_eq!(r.update().unwrap(), Status::Installed("1.0.0".into()));
    assert_eq!(r.text(), "one");
    let pack = english::installed(&r.cfg).unwrap();
    assert!(pack.starts_with(r.root.join("pkg/isolated/language")));
    assert!(!pack.join("FGOAC_Launcher.ps1").exists());
    assert_eq!(fs::read_dir(r.root.join("game/App")).unwrap().count(), 1, "the game's folder is untouched");
    /* the game is told where it is, only in English */
    for d in ["pkg/bin", "pkg/data"] {
        fs::create_dir_all(r.root.join(d)).unwrap();
    }
    fs::write(&r.cfg.runner, "").unwrap();
    let told = |cfg: &Config| launch::environment(cfg, &Settings::default(), &r.layout, &launch::check(cfg).unwrap()).into_iter().find(|(k, _)| *k == "FGO_LANGUAGE_PACK").map(|(_, v)| PathBuf::from(v));
    assert_eq!(told(&r.cfg).as_deref(), Some(Path::new(&slashes(&pack))));
    assert_eq!(told(&Config { language: "ja".into(), ..r.cfg.clone() }), None);

    r.sent();
    assert_eq!(r.update().unwrap(), Status::UpToDate("1.0.0".into()));
    assert_eq!(r.sent(), 0, "a release already checked is not read again");
    /* newer releases: the one before is kept, older ones go */
    for (version, text) in [("1.1.0", "two"), ("1.2.0", "three")] {
        r.release(version, text, true);
        assert_eq!(r.update().unwrap(), Status::Installed(version.into()));
        assert_eq!(r.text(), text);
    }
    let mut left: Vec<_> = fs::read_dir(r.root.join("pkg/isolated/language")).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
    left.sort();
    assert_eq!(left, ["1.1.0", "1.2.0", "state.json"]);
}

#[test]
fn a_release_with_the_same_files_is_not_downloaded() {
    let r = Rig::new("same");
    r.release("1.0.0", "one", true);
    r.update().unwrap();
    let own = r.root.join("game/App/Localization/en-fgoac");
    fs::create_dir_all(own.parent().unwrap()).unwrap();
    fs::rename(english::installed(&r.cfg).unwrap(), &own).unwrap(); /* now the game folder's own pack */
    let size = r.server.files.lock().unwrap()["/1.0.0/a.zip"].len() as u64;
    r.release("1.1.0", "one", true);
    r.sent();
    assert_eq!(r.update().unwrap(), Status::UpToDate("1.1.0".into()));
    assert!(size > 1 << 20 && r.sent() <= (1 << 20) + 65536);
    assert_eq!(english::installed(&r.cfg), None);
    assert!(english::available(&r.cfg));
    /* one changed file is enough */
    r.release("1.2.0", "two", true);
    assert_eq!(r.update().unwrap(), Status::Installed("1.2.0".into()));
    assert_eq!((r.text().as_str(), fs::read_to_string(own.join("rom/message/one.txt")).unwrap().as_str()), ("two", "one"));
}

#[test]
fn an_unsigned_or_escaping_release_installs_nothing() {
    let r = Rig::new("refuse");
    r.release("1.0.0", "one", true);
    r.update().unwrap();
    r.release("1.1.0", "bad", false);
    assert!(r.update().is_err());
    r.publish("1.2.0", &[("App\\Localization\\en-fgoac\\rom\\a", b"a"), ("App\\Localization\\en-fgoac\\..\\..\\outside.txt", b"x")], true);
    assert!(r.update().is_err());
    assert_eq!(r.text(), "one");
    assert!(!r.root.join("pkg/isolated/outside.txt").exists());
    r.server.files.lock().unwrap().clear();
    assert!(r.update().is_err());
    assert_eq!(r.text(), "one");
}

#[test]
fn an_interrupted_download_continues() {
    let r = Rig::new("resume");
    r.release("1.0.0", "one", true);
    let size = r.server.files.lock().unwrap()["/1.0.0/a.zip"].len() as u64;
    r.server.cut.store(700_000, Ordering::SeqCst);
    assert!(r.update().is_err());
    assert_eq!(english::installed(&r.cfg), None);
    r.sent();
    assert_eq!(r.update().unwrap(), Status::Installed("1.0.0".into()));
    assert!(r.sent() < size - 700_000 + (1 << 20) + 65536);
}

#[test]
fn only_11_51_is_the_right_game_and_older_packs_are_not_used() {
    let r = Rig::new("build");
    let game = Path::new(&r.cfg.image);
    assert_eq!(Build::of(game), Build::V1151);
    r.release("1.0.0", "one", true);
    r.update().unwrap();
    /* a pack installed for 11.00 by an earlier version of the launcher */
    let state = r.root.join("pkg/isolated/language/state.json");
    let text = fs::read_to_string(&state).unwrap();
    fs::write(&state, text.replace("App/Localization/en-fgoac/", "App/zh/")).unwrap();
    assert_eq!(english::installed(&r.cfg), None, "text for another build is never used");
    r.update().unwrap();
    assert_eq!(r.text(), "one");
    for (stamp, size) in [(0x643F_4ECD, 0x0203_4000), (0x65C5_AF1E, 0x0203_4000), (0x6500_0000, 0x0203_9000)] {
        fs::write(game, image(stamp, size)).unwrap();
        assert_eq!(Build::of(game), Build::Other);
    }
    fs::write(game, [0u8; 64]).unwrap();
    assert_eq!(Build::of(game), Build::Unreadable);
}

#[test]
fn a_file_the_pack_was_not_made_for_stays_the_game_s_own() {
    let r = Rig::new("kept");
    let app = r.root.join("game/App");
    fs::create_dir_all(app.join("rom/message")).unwrap();
    fs::write(app.join("rom/message/one.txt"), "original one").unwrap();
    fs::write(app.join("rom/message/two.txt"), "changed two").unwrap();
    assert_eq!(english::in_use(&r.cfg), None);
    let made_for = serde_json::json!({"format": 1, "files": {
        "rom/message/one.txt": sha(b"original one").to_uppercase(), "rom/message/two.txt": sha(b"original two"), "rom/message/new.txt": sha(b"")}});
    let made_for = format!("\u{feff}{made_for}");
    let base = "App\\Localization\\en-fgoac\\";
    let names: Vec<String> = ["rom\\message\\one.txt", "rom\\message\\two.txt", "rom\\message\\new.txt", "fgoac-overrides.json"].iter().map(|n| format!("{base}{n}")).collect();
    let bodies: [&[u8]; 4] = [b"1", b"2", b"3", made_for.as_bytes()];
    r.publish("1.0.0", &names.iter().map(String::as_str).zip(bodies).collect::<Vec<_>>(), true);
    r.update().unwrap();
    let list = |r: &Rig| english::in_use(&r.cfg).unwrap().1.map(|p| fs::read_to_string(p).unwrap());
    assert_eq!(list(&r).as_deref(), Some("rom/message/two.txt\n"));
    assert_eq!(list(&r).as_deref(), Some("rom/message/two.txt\n"), "the same from the note");
    /* the game is told, and asked again when its files change */
    for d in ["pkg/bin", "pkg/data"] {
        fs::create_dir_all(r.root.join(d)).unwrap();
    }
    fs::write(&r.cfg.runner, "").unwrap();
    let told = || launch::environment(&r.cfg, &Settings::default(), &r.layout, &launch::check(&r.cfg).unwrap()).into_iter().any(|(k, _)| k == "FGO_LANGUAGE_KEEP");
    assert!(told());
    fs::write(app.join("rom/message/two.txt"), "original two").unwrap();
    assert_eq!(list(&r), None);
    assert!(!told());
    fs::write(app.join("rom/message/one.txt"), "another").unwrap();
    assert_eq!(list(&r).as_deref(), Some("rom/message/one.txt\n"));
}
