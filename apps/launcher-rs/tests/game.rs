//! A game given as a folder or an archive. The archives are made here; ago.exe is only a header with the right stamp.
use fgo_launcher::core::{
    config::{Config, Layout, find_image, slashes},
    game::{Problem, Status, code, is_archive, prepare, prepared},
};
use std::{
    fs,
    io::Write,
    path::{Path, PathBuf},
    sync::{Mutex, atomic::AtomicBool},
};

fn program(stamp: u32) -> Vec<u8> {
    let mut b = vec![0u8; 1024 * 1024 + 2];
    let mut put = |at: usize, v: u32| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
    put(0, 0x5a4d);
    put(0x3c, 0x80);
    put(0x80, 0x4550);
    put(0x88, stamp);
    put(0x80 + 24 + 56, 0x0203_9000);
    b
}
const V1151: u32 = 0x65C5_AF1E;

struct Place(PathBuf, Layout, Config);
impl Place {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo game é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("pkg/bin")).unwrap();
        let layout = Layout::new(&root.join("pkg/bin"), Some(&root.join("pkg/isolated/config/launcher.cfg")));
        let mut cfg = Config::load(&layout).unwrap();
        cfg.profiles = slashes(&root.join("pkg/isolated/profiles"));
        Self(root, layout, cfg)
    }
    fn file(&self, name: &str, bytes: &[u8]) -> PathBuf {
        fs::write(self.0.join(name), bytes).unwrap();
        self.0.join(name)
    }
    fn state(&self) -> PathBuf {
        self.0.join("pkg/isolated")
    }
    /// Result, the ago.exe that was found and everything told on the way.
    fn run(&self, source: &Path, cancel: bool) -> (Result<(), Problem>, Option<PathBuf>, Vec<Status>) {
        let (found, told) = (Mutex::new(None), Mutex::new(vec![]));
        let result = prepare(source, &self.2, &self.1, &|s| told.lock().unwrap().push(s), &|p| *found.lock().unwrap() = Some(p.to_owned()), &AtomicBool::new(cancel));
        (result, found.into_inner().unwrap(), told.into_inner().unwrap())
    }
    /// Unpacked whole, playable, archive untouched, nothing outside the folder.
    fn accepts(&self, archive: &Path) {
        let before = fs::read(archive).unwrap();
        let (result, found, told) = self.run(archive, false);
        assert_eq!(result, Ok(()));
        let image = found.unwrap();
        assert_eq!(slashes(&image), slashes(&self.state().join("game/FGO é/App/ago.exe")));
        assert_eq!(fs::read(&image).unwrap(), program(V1151));
        assert_eq!(fs::read(image.with_file_name("rom.txt")).unwrap(), b"data");
        assert!(told.iter().any(|s| matches!(s, Status::Unpacking(a, b) if a == b && *b > 1 << 20)), "{told:?}");
        assert_eq!(fs::read(archive).unwrap(), before);
        assert!(!self.state().join("game.unpacking").exists());
        assert!(!self.state().join("evil.txt").exists() && !self.0.join("evil.txt").exists());
        /* once more: the first copy stays */
        assert_eq!(slashes(&self.run(archive, false).1.unwrap()), slashes(&self.state().join("game-2/FGO é/App/ago.exe")));
        assert!(image.is_file());
    }
}
impl Drop for Place {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn zip_of(files: &[(&str, &[u8])]) -> Vec<u8> {
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(vec![]));
    for (name, data) in files {
        zip.start_file(*name, zip::write::SimpleFileOptions::default()).unwrap();
        zip.write_all(data).unwrap();
    }
    zip.finish().unwrap().into_inner()
}

/// RAR 4, stored.
fn rar_of(files: &[(&str, &[u8])]) -> Vec<u8> {
    fn block(body: &[u8]) -> Vec<u8> {
        let crc = crc32fast::hash(body) as u16;
        [&crc.to_le_bytes()[..], body].concat()
    }
    let mut out = b"Rar!\x1a\x07\x00".to_vec();
    out.extend(block(&[0x73, 0, 0, 13, 0, 0, 0, 0, 0, 0, 0]));
    for (name, data) in files {
        /* plain name, zero, then the UTF-16 name with "both bytes follow" flags */
        let mut encoded = name.replace('é', "_").replace('/', "\\").into_bytes();
        encoded.extend([0, 0]);
        for four in name.replace('/', "\\").encode_utf16().collect::<Vec<_>>().chunks(4) {
            encoded.push(0xaa);
            four.iter().for_each(|c| encoded.extend(c.to_le_bytes()));
        }
        let mut body = vec![0x74];
        body.extend(0x8200u16.to_le_bytes());
        body.extend((32 + encoded.len() as u16).to_le_bytes());
        body.extend((data.len() as u32).to_le_bytes());
        body.extend((data.len() as u32).to_le_bytes());
        body.push(2);
        body.extend(crc32fast::hash(data).to_le_bytes());
        body.extend(0x5000_0000u32.to_le_bytes());
        body.extend([20, 0x30]);
        body.extend((encoded.len() as u16).to_le_bytes());
        body.extend(0x20u32.to_le_bytes());
        body.extend(encoded);
        out.extend(block(&body));
        out.extend_from_slice(data);
    }
    out.extend(block(&[0x7b, 0, 0x40, 7, 0]));
    out
}

fn seven_of(files: &[(&str, &[u8])], path: &Path) {
    let mut w = sevenz_rust2::ArchiveWriter::create(path).unwrap();
    let entries = files.iter().map(|(n, _)| sevenz_rust2::ArchiveEntry::new_file(n)).collect();
    let data = files.iter().map(|(_, d)| sevenz_rust2::SourceReader::new(*d)).collect();
    w.push_archive_entries(entries, data).unwrap();
    w.finish().unwrap();
}

/// Two of the five try to leave the folder.
fn unpacks(kind: &str, make: impl Fn(&[(&str, &[u8])], &Path)) {
    let game = program(V1151);
    let files: [(&str, &[u8]); 5] = [("FGO é/readme.txt", b"hi"), ("../evil.txt", b"no"), ("../../evil.txt", b"no"), ("FGO é/App/ago.exe", &game), ("FGO é/App/rom.txt", b"data")];
    let p = Place::new(kind);
    let archive = p.0.join(format!("My game.{kind}"));
    make(&files, &archive);
    p.accepts(&archive);
}
#[test]
fn zip_is_unpacked_and_cannot_write_elsewhere() {
    unpacks("ZIP", |files, path| fs::write(path, zip_of(files)).unwrap());
}
#[test]
fn rar_is_unpacked_and_cannot_write_elsewhere() {
    unpacks("rar", |files, path| fs::write(path, rar_of(files)).unwrap());
}
#[test]
fn seven_zip_is_unpacked_and_cannot_write_elsewhere() {
    unpacks("7z", seven_of);
}

#[test]
fn what_cannot_be_used_is_refused_and_leaves_nothing() {
    let p = Place::new("refused");
    let game = program(V1151);
    let cases = [
        (p.file("none.zip", &zip_of(&[("a.txt", b"x")])), Problem::NoGame),
        (p.file("other.zip", &zip_of(&[("App/ago.exe", &program(1))])), Problem::OtherBuild),
        (p.file("none.rar", &rar_of(&[("a.txt", b"x")])), Problem::NoGame),
    ];
    for (archive, problem) in cases {
        assert_eq!(p.run(&archive, false).0, Err(problem));
    }
    let whole = zip_of(&[("App/ago.exe", &game)]);
    assert_eq!(p.run(&p.file("ok.zip", &whole), true).0, Err(Problem::Cancelled));
    for (name, bytes) in [("cut.zip", &whole[..whole.len() / 2]), ("junk.rar", b"not a rar"), ("junk.7z", b"not a 7z")] {
        assert!(matches!(p.run(&p.file(name, bytes), false).0, Err(Problem::Other(_))), "{name}");
    }
    /* damaged data inside a good archive */
    let mut bad = rar_of(&[("App/ago.exe", &game)]);
    let at = bad.len() / 2;
    bad[at] ^= 1;
    assert!(matches!(p.run(&p.file("bad.rar", &bad), false).0, Err(Problem::Other(_))));
    assert!(!p.state().join("game").exists() && !p.state().join("game.unpacking").exists());
}

#[test]
fn a_package_with_the_compiler_wants_the_original_program() {
    let p = Place::new("code");
    assert!(prepared(&p.2, &p.1) && code(&p.2, &p.1).is_none());
    fs::create_dir_all(p.0.join("pkg/share/recomp")).unwrap();
    let out = code(&p.2, &p.1).unwrap();
    assert!(!prepared(&p.2, &p.1) && slashes(&out).starts_with(&slashes(&p.state().join("game-code"))));
    fs::create_dir_all(p.0.join("g/App")).unwrap();
    let image = p.file("g/App/ago.exe", &program(V1151));
    assert_eq!(p.run(&image, false).0, Err(Problem::Modified));
    /* already made for this version: nothing is done again */
    fs::create_dir_all(out.parent().unwrap()).unwrap();
    fs::write(&out, b"x").unwrap();
    assert_eq!(p.run(&image, false).0, Ok(()));
    assert!(prepared(&p.2, &p.1));
}

#[test]
fn the_game_is_found_in_a_folder_above() {
    let p = Place::new("deep");
    fs::create_dir_all(p.0.join("d/one/two/App")).unwrap();
    fs::create_dir_all(p.0.join("d/backup")).unwrap();
    p.file("d/backup/ago.exe", &program(V1151));
    let image = p.file("d/one/two/App/ago.exe", &program(V1151));
    assert_eq!(slashes(&find_image(&p.0.join("d")).unwrap()), slashes(&image));
    assert!(is_archive(Path::new("a.RAR")) && !is_archive(Path::new("a.exe")));
}
