//! The folder to copy to a PlayStation 5, from the game that is already set up here: the title made on this PC
//! (`fgo_recomp::console`) with the parts in `share/ps5`, the game's files and the English pack in use. The game's copy is only
//! read: its files get a second name in the new folder where the disk can do that, which takes no space, and are copied otherwise.
use super::{
    config::{Config, Layout, clean},
    english, game,
};
use fgo_recomp::{compile::Step, console};
use std::{
    fs, io,
    path::{Path, PathBuf},
};

fn problem(at: &Path) -> impl Fn(io::Error) -> String + '_ {
    move |e| format!("{}: {e}", at.display())
}

/// Every file below `from`, by its path from there.
fn files(from: &Path) -> Result<Vec<(PathBuf, u64)>, String> {
    let (mut found, mut folders) = (Vec::new(), vec![PathBuf::new()]);
    while let Some(folder) = folders.pop() {
        let at = from.join(&folder);
        for entry in fs::read_dir(&at).map_err(problem(&at))? {
            let entry = entry.map_err(problem(&at))?;
            let (name, about) = (folder.join(entry.file_name()), entry.metadata().map_err(problem(&at))?);
            if about.is_dir() { folders.push(name) } else { found.push((name, about.len())) }
        }
    }
    found.sort();
    Ok(found)
}

/// Puts what is below `from` below `to`; a file that is there with the same size and time stays.
fn place(from: &Path, to: &Path, what: &str, say: &dyn Fn(String)) -> Result<(), String> {
    let list = files(from)?;
    let (all, mut done, mut told) = (list.iter().map(|f| f.1).sum::<u64>(), 0u64, 0u64);
    for (name, size) in &list {
        let (source, target) = (from.join(name), to.join(name));
        let time = |p: &Path| fs::metadata(p).and_then(|m| Ok((m.len(), m.modified()?))).ok();
        if time(&target).is_none() || time(&target) != time(&source) {
            let folder = target.parent().unwrap_or(to);
            fs::create_dir_all(folder).map_err(problem(folder))?;
            if target.exists() {
                fs::remove_file(&target).map_err(problem(&target))?;
            }
            if fs::hard_link(&source, &target).is_err() {
                let free = fs4::available_space(folder).map_err(problem(folder))?;
                if free < all - done {
                    return Err(format!("Not enough disk space in {}: {} GB are needed, {} GB are free.", to.display(), (all - done).div_ceil(1 << 30), free >> 30));
                }
                fs::copy(&source, &target).map_err(problem(&target))?;
            }
        }
        done += size;
        if done - told >= 2 << 30 || done == all && told != all {
            told = done;
            say(format!("{what}: {:.1} of {:.1} GB", done as f64 / 1e9, all as f64 / 1e9));
        }
    }
    Ok(())
}

/// Makes the title's folder in `to` and returns it. What is said and the error are for the player.
pub fn make(cfg: &Config, layout: &Layout, to: &Path, say: &(dyn Fn(String) + Sync)) -> Result<PathBuf, String> {
    let share = clean(&layout.bin.join("../share"));
    let (tools, kit) = (share.join("recomp"), share.join("ps5"));
    if !kit.join("link.txt").is_file() || !tools.is_dir() {
        return Err("The PS5 kit has to be unpacked into the folder of Project Chaldea for Windows, the one with \"Project Chaldea.bat\".".into());
    }
    let image = PathBuf::from(&cfg.image);
    if !cfg.game_found() {
        return Err("Start Project Chaldea first and choose your game there.".into());
    }
    let app = image.parent().unwrap_or(Path::new("."));
    if !app.join("rom").is_dir() {
        return Err(format!("The game's folder \"rom\" is not beside {}.", image.display()));
    }
    let out = to.join(console::TITLE);
    fs::create_dir_all(&out).map_err(problem(&out))?;
    let step = |s: Step| match s {
        Step::Checking => say("Checking your copy of the game".into()),
        Step::Compiling { done, total } if done % 20 == 0 || done == total => say(format!("Building the game for the PS5: part {done} of {total}")),
        Step::Compiling { .. } => {}
        Step::Linking => say("Finishing the program".into()),
    };
    console::title(&image, &tools, &kit, &game::state(cfg).join("ps5-work"), &out, &step, &Default::default())?;
    place(&clean(&layout.bin.join("../data")), &out.join("data"), "Settings of the program", &|_| ())?;
    place(&share.join("fsr1"), &out.join("share/fsr1"), "FSR 1", &|_| ())?;
    let game = out.join("game/App");
    fs::create_dir_all(&game).map_err(problem(&game))?;
    fs::copy(&image, game.join("ago.exe")).map_err(problem(&game))?;
    place(&app.join("rom"), &game.join("rom"), "The game's files", say)?;
    let mut ini = String::from("# Read by the title at each start; made with the title's folder.\r\n");
    match english::in_use(cfg).filter(|_| cfg.language == "en") {
        Some((pack, kept)) => {
            place(&pack, &game.join("Localization/en-fgoac"), "The English pack", say)?;
            if let Some(list) = kept {
                fs::copy(&list, game.join("Localization/kept.txt")).map_err(problem(&list))?;
                ini += "FGO_LANGUAGE_KEEP=/app0/game/App/Localization/kept.txt\r\n";
            }
        }
        None => {
            say("Without the English pack: the game will be in Japanese. For English, set \"Game language\" to English in the launcher's Settings, wait for the pack, then make this folder again.".into());
            ini += "FGO_LANGUAGE=ja\r\n";
        }
    }
    let at = out.join("fgo.ini");
    fs::write(&at, ini).map_err(problem(&at))?;
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn files_are_placed_once_and_the_originals_stay() {
        let root = std::env::temp_dir().join(format!("chaldea-ps5-{}", std::process::id()));
        let (from, to) = (root.join("Jaime été"), root.join("to"));
        fs::create_dir_all(from.join("a/b")).unwrap();
        fs::write(from.join("a/b/one"), b"1").unwrap();
        fs::write(from.join("two"), b"22").unwrap();
        assert_eq!(files(&from).unwrap(), [(Path::new("a").join("b").join("one"), 1), ("two".into(), 2)]);
        for _ in 0..2 {
            place(&from, &to, "", &|_| ()).unwrap();
        }
        assert_eq!(fs::read(to.join("a/b/one")).unwrap(), b"1");
        /* another file of the player's in its place: the new folder follows, by a new name and not by writing into the old one */
        let before = fs::read(to.join("two")).unwrap();
        fs::remove_file(from.join("two")).unwrap();
        fs::write(from.join("two"), b"333").unwrap();
        place(&from, &to, "", &|_| ()).unwrap();
        assert_eq!((before, fs::read(to.join("two")).unwrap()), (b"22".to_vec(), b"333".to_vec()));
        fs::remove_dir_all(&root).unwrap();
        assert!(files(&root).is_err());
    }
}
