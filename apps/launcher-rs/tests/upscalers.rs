//! NVIDIA's and AMD's files, fetched from a small local server: only the right bytes are kept, and the game is told where.
use fgo_launcher::core::{
    config::{Config, Layout, slashes},
    launch,
    settings::Settings,
    fsr4, upscalers::{self, Fetcher, Kind, Piece, Set, Status},
};
use ring::digest;
use std::{
    fs,
    io::{BufRead, BufReader, Write},
    net::TcpListener,
    path::PathBuf,
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
    },
    time::{Duration, Instant},
};

/// Serves `body` for every path, from the byte that is asked for. The first answer stops after `cut` bytes when not 0.
fn serve(body: Vec<u8>, cut: usize) -> (String, Arc<AtomicUsize>) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let (base, asked) = (format!("http://{}", listener.local_addr().unwrap()), Arc::new(AtomicUsize::new(0)));
    let count = asked.clone();
    std::thread::spawn(move || {
        for stream in listener.incoming() {
            let Ok(mut stream) = stream else { return };
            let head: Vec<String> = BufReader::new(stream.try_clone().unwrap()).lines().map_while(Result::ok).take_while(|l| !l.is_empty()).collect();
            let from = head.iter().find_map(|l| l.to_lowercase().strip_prefix("range: bytes=")?.trim_end_matches('-').parse::<usize>().ok()).unwrap_or(0);
            let rest = &body[from.min(body.len())..];
            let _ = write!(stream, "HTTP/1.1 206 Partial Content\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", rest.len());
            let first = count.fetch_add(1, Ordering::SeqCst) == 0;
            let _ = stream.write_all(if first && cut > 0 { &rest[..cut] } else { rest });
        }
    });
    (base, asked)
}

struct Place(PathBuf, Layout, Config);
impl Place {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo upscalers é {name} {}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        let layout = Layout::new(&root.join("pkg/bin"), Some(&root.join("pkg/isolated/config/launcher.cfg")));
        let mut cfg = Config::default_for(&layout);
        cfg.profiles = slashes(&root.join("pkg/isolated/profiles"));
        Self(root, layout, cfg)
    }
}
impl Drop for Place {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn set(base: &str, body: &[u8]) -> Set {
    let sha256 = digest::digest(&digest::SHA256, body).as_ref().iter().map(|b| format!("{b:02x}")).collect();
    Set { folder: "test-1".into(), pieces: vec![Piece { name: "one.dll".into(), url: format!("{base}/one.dll"), size: body.len() as u64, sha256 }], made: None }
}
fn bytes() -> Vec<u8> {
    (0..200_000u32).flat_map(|i| i.wrapping_mul(2_654_435_761).to_le_bytes()).collect()
}

#[test]
fn a_stopped_download_continues_and_is_kept_once() {
    let place = Place::new("continue");
    let (base, asked) = serve(bytes(), 300_000);
    let set = set(&base, &bytes());
    assert!(set.download(&place.2, &|_, _| {}).is_err());
    assert_eq!(set.ready(&place.2), None);
    set.download(&place.2, &|have, all| assert!(have >= 300_000 || have == 0 && all == 800_000)).unwrap();
    let dir = set.ready(&place.2).unwrap();
    assert_eq!(dir, place.0.join("pkg/isolated/upscalers/test-1"));
    assert_eq!(fs::read(dir.join("one.dll")).unwrap(), bytes());
    assert_eq!(fs::read_dir(&dir).unwrap().count(), 1);
    set.download(&place.2, &|_, _| {}).unwrap();
    assert_eq!(asked.load(Ordering::SeqCst), 2); /* it was there: nothing more was asked */
}

#[test]
fn other_bytes_than_the_right_ones_are_never_kept() {
    let place = Place::new("wrong");
    let mut wrong = bytes();
    wrong[1234] ^= 1;
    let set = set(&serve(wrong, 0).0, &bytes());
    let e = set.download(&place.2, &|_, _| {}).unwrap_err();
    assert!(e.to_string().contains("not kept"), "{e}");
    assert_eq!(set.ready(&place.2), None);
    assert_eq!(fs::read_dir(place.0.join("pkg/isolated/upscalers/test-1")).unwrap().count(), 0);
}

#[test]
fn a_server_that_sends_too_much_is_refused() {
    let place = Place::new("much");
    let mut more = bytes();
    more.resize(more.len() + 5_000_000, 0);
    let set = set(&serve(more, 0).0, &bytes());
    assert!(set.download(&place.2, &|_, _| {}).is_err());
    assert_eq!(set.ready(&place.2), None);
}

#[test]
fn the_window_follows_a_download_and_its_failure() {
    let place = Place::new("window");
    let end = |f: &Fetcher| {
        let begin = Instant::now();
        while f.busy() {
            assert!(begin.elapsed() < Duration::from_secs(30));
            std::thread::sleep(Duration::from_millis(5));
        }
        f.status()
    };
    let f = Fetcher::default();
    f.start(&place.2, Kind::Dlss, set(&serve(bytes(), 0).0, &bytes()), || {});
    assert_eq!(end(&f), Status::Done(Kind::Dlss));
    let gone = Set { folder: "test-2".into(), ..set("http://127.0.0.1:9", &bytes()) };
    f.start(&place.2, Kind::Fsr, gone, || {});
    assert!(matches!(end(&f), Status::Failed(Kind::Fsr, _)));
}

#[test]
fn the_game_is_told_where_the_files_are_only_when_all_are_there() {
    let place = Place::new("told");
    let told = |name: &str| {
        let places = launch::Places { output: "o".into(), profiles: "p".into(), shader_cache: "s".into(), ..Default::default() };
        launch::environment(&place.2, &Settings::default(), &place.1, &places).into_iter().find(|(n, _)| *n == name).map(|v| v.1)
    };
    assert_eq!((told("FGO_DLSS_RUNTIME_DIR"), told("FGO_FFX_RUNTIME_DIR")), (None, None));
    for (kind, name) in [(Kind::Dlss, "FGO_DLSS_RUNTIME_DIR"), (Kind::Fsr, "FGO_FFX_RUNTIME_DIR")] {
        let set = kind.official();
        let dir = place.0.join("pkg/isolated/upscalers").join(&set.folder);
        fs::create_dir_all(&dir).unwrap();
        for p in &set.pieces {
            assert_eq!(upscalers::ready(&place.2, kind), None);
            assert_eq!(told(name), None);
            fs::File::create(dir.join(&p.name)).unwrap().set_len(p.size).unwrap();
        }
        if let Some((name, size, _)) = set.made {
            assert_eq!(upscalers::ready(&place.2, kind), None);
            fs::File::create(dir.join(name)).unwrap().set_len(size).unwrap();
        }
        for p in &set.pieces {
            assert!(p.url.starts_with("https://raw.githubusercontent.com/") && p.url.ends_with(&p.name) && p.sha256.len() == 64);
        }
        assert!(told(name).unwrap().replace('\\', "/").ends_with(&format!("upscalers/{}", set.folder)));
    }
}

#[test]
fn a_file_made_from_a_download_is_the_one_that_stays() {
    let place = Place::new("made");
    let make: upscalers::Make = |from, to| fs::write(to, &fs::read(from)?[..10]);
    let set = Set { made: Some(("made.bin", 10, make)), ..set(&serve(bytes(), 0).0, &bytes()) };
    set.download(&place.2, &|_, _| {}).unwrap();
    let dir = set.ready(&place.2).unwrap();
    assert_eq!(fs::read_dir(&dir).unwrap().map(|e| e.unwrap().file_name()).collect::<Vec<_>>(), ["made.bin"]);
    let broken: upscalers::Make = |_, _| Err(std::io::Error::other("no"));
    let set = Set { folder: "test-3".into(), made: Some(("made.bin", 10, broken)), ..set };
    assert!(set.download(&place.2, &|_, _| {}).is_err());
    assert_eq!(set.ready(&place.2), None);
}

#[test]
fn the_fsr4_data_comes_out_of_the_dll_piece_by_piece() {
    use std::io::Write;
    let packed = |b: &[u8]| {
        let mut z = flate2::write::ZlibEncoder::new(Vec::new(), flate2::Compression::best());
        z.write_all(b).unwrap();
        z.finish().unwrap()
    };
    let (one, two) = (packed(&[7; 20]), packed(&[9; 5]));
    let dll = [&b"xx"[..], &one, b"raw!", &two].concat();
    let parts = format!("z 2 {}\nr {} 4\nz {} {}\n", one.len(), 2 + one.len(), 6 + one.len(), two.len());
    let want = [&[7u8; 20][..], &[0; 12], b"raw!", &[0; 12], &[9; 5]].concat();
    assert_eq!(fsr4::unpack(&dll, &parts, 53).unwrap(), want);
    assert!(fsr4::unpack(&dll, &parts, 52).is_err());
    assert!(fsr4::unpack(&dll[..dll.len() - 1], &parts, 53).is_err());
    assert_eq!(fsr4::PARTS.lines().count(), 1019);
    /* the real one, where it is (the test of the whole table) */
    if let Some(real) = std::env::var_os("FGO_TEST_FSR_DLL") {
        let to = std::env::temp_dir().join(format!("fgo fsr4 {}.bin", std::process::id()));
        fsr4::make(real.as_ref(), &to).unwrap();
        assert_eq!(fs::metadata(&to).unwrap().len(), fsr4::SIZE);
        fs::remove_file(to).unwrap();
    }
}
