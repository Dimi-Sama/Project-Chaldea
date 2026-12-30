//! Developer commands of the recompiler. The launcher uses the library.
//!   fgo-recomp map <ago.exe> <checked translation dir> <out.map>   make the map from an existing translation
//!   fgo-recomp check <ago.exe> <map> <checked translation dir>     translate and compare byte for byte
//!   fgo-recomp build <ago.exe> <tools dir> <work dir> <out>        what the launcher does
//!   fgo-recomp ps5 <ago.exe> <tools dir> <kit dir> <work dir> <out>   the same for a PlayStation 5 (console.rs)
use std::collections::BTreeMap;
use std::path::Path;
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use fgo_recomp::image::Image;
use fgo_recomp::lift::Decoder;
use fgo_recomp::map::{Func, Map, Set};
use fgo_recomp::{Result, translate};
use libsla::{OpCode, PseudoOp};

fn read(path: &Path) -> Result<Vec<u8>> {
    std::fs::read(path).map_err(|e| format!("{}: {e}", path.display()))
}

fn threads() -> usize {
    std::thread::available_parallelism().map_or(4, |n| n.get())
}

/// Address of a label line ` L_140001000: ;` (not the inner ` L_140001000_2: ;`).
fn label(line: &str) -> Option<u64> {
    u64::from_str_radix(line.strip_prefix(" L_")?.strip_suffix(": ;")?, 16).ok()
}

/// Learns the names of an instruction's opaque operations. LOCK and UNLOCK are no longer in the checked text.
fn pair(numbers: &mut Vec<u32>, spoken: &mut Vec<String>, names: &Mutex<BTreeMap<u32, String>>) -> Result<()> {
    if spoken.is_empty() && numbers.len() == 2 {
        *spoken = vec!["LOCK".into(), "UNLOCK".into()];
    }
    if spoken.len() != numbers.len() {
        return Err(format!("operations {numbers:?} do not match {spoken:?}"));
    }
    for (n, name) in numbers.drain(..).zip(spoken.drain(..)) {
        if names.lock().unwrap().insert(n, name.clone()).is_some_and(|old| old != name) {
            return Err(format!("operation {n} has two names"));
        }
    }
    Ok(())
}

fn functions(text: &str, decoder: &Decoder, base: u64, names: &Mutex<BTreeMap<u32, String>>) -> Result<Vec<Func>> {
    let mut all = Vec::new();
    let mut f = Func::default();
    let (mut next, mut here) = (0, 0);
    let (mut numbers, mut spoken) = (Vec::<u32>::new(), Vec::<String>::new());
    let rva = |va: u64| (va - base) as u32;
    for line in text.lines() {
        if let Some(name) = line.strip_prefix("void f_").and_then(|r| r.strip_suffix("(cpu_t *s) {")) {
            f = Func { rva: u32::from_str_radix(name, 16).map_err(|e| e.to_string())?, ..Func::default() };
            next = 0;
        } else if let Some(at) = label(line) {
            pair(&mut numbers, &mut spoken, names)?;
            let at = rva(at);
            let i = decoder.decode(at)?;
            if at == next && !f.runs.is_empty() {
                f.runs.last_mut().unwrap().1 += 1;
            } else {
                f.runs.push((at, 1));
            }
            here = at;
            next = at + i.len;
            numbers = i.ops.iter().filter(|o| o.code == OpCode::Pseudo(PseudoOp::CallOther)).map(|o| o.inputs[0].off as u32).collect();
        } else if line.contains("LIFT_SWITCH(0x") || line.contains("fgo_boot_repaired_switch(s") {
            let targets = line.split(" case 0x").skip(1).map(|c| rva(u64::from_str_radix(c.split("ULL").next().unwrap(), 16).unwrap())).collect();
            f.switches.push((here, targets));
        } else if let Some(rest) = line.strip_prefix("  LIFT_EH_RESUME(0x") {
            f.resume.push(rva(u64::from_str_radix(rest.split("ULL").next().unwrap(), 16).map_err(|e| e.to_string())?));
        } else if line == "}" {
            all.push(std::mem::take(&mut f));
        }
        spoken.extend(line.split("callother(s, \"").skip(1).map(|c| c.split('"').next().unwrap().to_string()));
        if line == "}" {
            pair(&mut numbers, &mut spoken, names)?;
        }
    }
    Ok(all)
}

fn make(exe: &str, dir: &str, out: &str) -> Result<()> {
    let image = Image::parse(read(Path::new(exe))?)?;
    let names = Mutex::new(BTreeMap::new());
    let falls = Mutex::new(Vec::new());
    let repaired = Mutex::new(Vec::new());
    let mut map = Map { image_sha256: image.sha256(), imports: (0x12c0000, 0x12c0000 + 5672), gl: (0x1c82290, 0x1c91980), ..Map::default() };
    for name in ["pool", "extra2", "extra3"] {
        let mut files: Vec<_> = std::fs::read_dir(Path::new(dir).join(name)).map_err(|e| e.to_string())?.flatten().map(|e| e.path()).filter(|p| p.extension().is_some_and(|x| x == "c")).collect();
        files.sort();
        let chunks = Mutex::new(vec![Vec::new(); files.len()]);
        let items: Vec<_> = files.iter().enumerate().collect();
        translate::parallel(&items, threads(), || Decoder::new(&image), |d, (i, path)| {
            let text = String::from_utf8(read(path)?).map_err(|e| e.to_string())?;
            let tails = text.lines().filter(|l| l.starts_with("  DCALL(f_") && l.ends_with("); return;"));
            falls.lock().unwrap().extend(tails.filter_map(|l| u32::from_str_radix(l.split(", 0x").nth(1)?.split(')').next()?, 16).ok()));
            let list = functions(&text, d, image.base, &names)?;
            if text.contains("fgo_boot_repaired_switch(s") {
                // the one jump of that function
                let line = text.lines().position(|l| l.contains("fgo_boot_repaired_switch(s")).unwrap();
                let at = text.lines().take(line).filter_map(label).last().unwrap();
                repaired.lock().unwrap().push((at - image.base) as u32);
            }
            chunks.lock().unwrap()[*i] = list;
            Ok(())
        })?;
        map.sets.push(Set { name: name.into(), chunks: chunks.into_inner().unwrap() });
    }
    let promoted = String::from_utf8(read(&Path::new(dir).join("promoted/promoted.c"))?).map_err(|e| e.to_string())?;
    map.promoted = promoted.lines().filter_map(|l| u32::from_str_radix(l.strip_prefix("  {0x")?.split(',').next()?, 16).ok()).collect();
    let mut falls = falls.into_inner().unwrap();
    falls.sort_unstable();
    map.falls = falls;
    map.repaired = repaired.into_inner().unwrap();
    map.userops = names.into_inner().unwrap().into_iter().collect();
    let bytes = map.save();
    if Map::load(&bytes)? != map {
        return Err("the map does not read back".into());
    }
    std::fs::write(out, &bytes).map_err(|e| e.to_string())?;
    println!("{} functions, {} promoted, {} operations, {} bytes", map.functions(), map.promoted.len(), map.userops.len(), bytes.len());
    for (n, name) in &map.userops {
        print!("{n}={name} ");
    }
    println!();
    Ok(())
}

fn check(exe: &str, map: &str, dir: &str) -> Result<()> {
    let image = Image::parse(read(Path::new(exe))?)?;
    let map = Map::load(&read(Path::new(map))?)?;
    if image.sha256() != map.image_sha256 {
        return Err("this is not the ago.exe of the map".into());
    }
    let (same, different, shown) = (AtomicUsize::new(0), AtomicUsize::new(0), AtomicUsize::new(0));
    translate::chunks(&image, &map, threads(), |set, number, text| {
        let path = Path::new(dir).join(set).join(format!("chunk_{number:04}.c"));
        let expected = String::from_utf8(read(&path)?).map_err(|e| e.to_string())?.replace("\r\n", "\n");
        if expected == text {
            same.fetch_add(1, Ordering::Relaxed);
            return Ok(());
        }
        different.fetch_add(1, Ordering::Relaxed);
        if shown.fetch_add(1, Ordering::Relaxed) < 8 {
            let at = expected.lines().zip(text.lines()).position(|(a, b)| a != b).unwrap_or(0);
            let around = |t: &str| t.lines().skip(at.saturating_sub(2)).take(6).collect::<Vec<_>>().join("\n");
            println!("{set}/{number} line {}\nEXPECTED\n{}\nGOT\n{}\n", at + 1, around(&expected), around(&text));
        }
        Ok(())
    })?;
    println!("{} chunks identical, {} different", same.load(Ordering::Relaxed), different.load(Ordering::Relaxed));
    if different.load(Ordering::Relaxed) > 0 { Err("the translation differs".into()) } else { Ok(()) }
}

/// The files besides the chunks: tables and promoted functions.
fn check_rest(exe: &str, map: &str, dir: &str) -> Result<()> {
    let image = Image::parse(read(Path::new(exe))?)?;
    let map = Map::load(&read(Path::new(map))?)?;
    let called = translate::chunks(&image, &map, threads(), |_, _, _| Ok(()))?;
    let (functions, table) = translate::tables(&map, &called);
    let promoted = fgo_recomp::promote::file(&image, &map)?;
    let mut bad = 0;
    for (name, text) in [("lift_funcs.h", functions), ("lift_table.h", table), ("promoted/promoted.c", promoted)] {
        let expected = String::from_utf8(read(&Path::new(dir).join(name))?).map_err(|e| e.to_string())?.replace("\r\n", "\n");
        if expected == text {
            println!("{name} identical");
            continue;
        }
        bad += 1;
        let at = expected.lines().zip(text.lines()).position(|(a, b)| a != b).unwrap_or(0);
        println!("{name} differs at line {}\nEXPECTED {}\nGOT      {}", at + 1, expected.lines().nth(at).unwrap_or(""), text.lines().nth(at).unwrap_or(""));
    }
    if bad > 0 { Err("the generated files differ".into()) } else { Ok(()) }
}

fn timed(make: impl FnOnce(&(dyn Fn(fgo_recomp::compile::Step) + Sync)) -> Result<()>) -> Result<()> {
    let begun = std::time::Instant::now();
    let r = make(&|s| match s {
        fgo_recomp::compile::Step::Compiling { done, total } if done % 20 != 0 && done != total => {}
        s => println!("{:6.1} s  {s:?}", begun.elapsed().as_secs_f32()),
    });
    println!("{:6.1} s  {}", begun.elapsed().as_secs_f32(), fgo_recomp::compile::build_id());
    r
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let result = match args[..] {
        ["map", exe, dir, out] => make(exe, dir, out),
        ["check", exe, map, dir] => check(exe, map, dir).and_then(|()| check_rest(exe, map, dir)),
        ["build", exe, tools, work, out] => timed(|show| fgo_recomp::compile::prepare(Path::new(exe), Path::new(tools), Path::new(work), Path::new(out), show, &Default::default())),
        ["ps5", exe, tools, kit, work, out] => {
            timed(|show| fgo_recomp::console::title(Path::new(exe), Path::new(tools), Path::new(kit), Path::new(work), Path::new(out), show, &Default::default()))
        }
        _ => Err("usage: fgo-recomp map <ago.exe> <dir> <out> | check <ago.exe> <map> <dir> | build <ago.exe> <tools> <work> <out> | ps5 <ago.exe> <tools> <kit> <work> <out>".into()),
    };
    if let Err(e) = result {
        eprintln!("{e}");
        std::process::exit(1);
    }
}
