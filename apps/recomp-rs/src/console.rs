//! The title for a PlayStation 5: the game's parts, compiled here on the player's PC, joined with the finished rest of the program
//! (the package's share/ps5, made by scripts/ps5/kit.sh, which holds nothing of the game). The result holds the translated game and
//! is for its owner only.
use crate::{
    Result,
    compile::{self, Step, command, console_objects, io, listed, run},
    image::Image,
};
use std::{ffi::OsString, fs, path::Path, sync::atomic::AtomicBool};

pub const TITLE: &str = "PPSA99414";

/// lld goes by its name, and the package has it as the linker for Windows.
const LINKER: &str = if cfg!(windows) { "lld-link.exe" } else { "ld.lld" };
const OBJCOPY: &str = if cfg!(windows) { "llvm-objcopy.exe" } else { "llvm-objcopy" };
const TOOL: &str = if cfg!(windows) { "ps5-native-tool.exe" } else { "ps5-native-tool" };

/// Makes the title's program and system folders in `out`. `tools` holds the compiler, `kit` the rest of the title; `work` keeps the
/// parts already made and is removed after success.
pub fn title(game: &Path, tools: &Path, kit: &Path, work: &Path, out: &Path, progress: &(dyn Fn(Step) + Sync), cancel: &AtomicBool) -> Result<()> {
    progress(Step::Checking);
    let map = compile::game_map()?;
    let image = Image::parse(fs::read(game).map_err(io(game))?)?;
    if image.sha256() != map.image_sha256 {
        return Err("this ago.exe is not the program of version 11.51".into());
    }
    let (linker, objcopy, tool) = (tools.join(LINKER), kit.join(OBJCOPY), kit.join(TOOL));
    for needed in [&linker, &objcopy, &tool, &kit.join("link.txt"), &kit.join("link-end.txt")] {
        if !needed.is_file() {
            return Err(format!("missing: {}", needed.display()));
        }
    }
    let objects = console_objects(&image, &map, tools, work, progress, cancel)?;
    progress(Step::Linking);
    let at = |name: &str| work.join(name);
    /* the list is read by the linker itself: '@' and a path, in one argument */
    let named = |path: &Path| {
        let mut s = OsString::from("@");
        s.push(path);
        s
    };
    let lld = || {
        let mut c = command(&linker);
        c.args(["-flavor", "gnu"]);
        c
    };
    /* the game has names of its own that the runtime has too: only its one entry stays visible */
    let mut c = lld();
    c.args(["-m", "elf_x86_64", "-r", "--gc-sections", "-e", "fgo_game_module_open", "-u", "fgo_game_module_open", "-o"]).arg(at("all.o")).arg(named(&listed(&objects, work)?));
    run(c, cancel)?;
    let mut c = command(&objcopy);
    c.arg("--keep-global-symbol=fgo_game_module_open").arg(at("all.o")).arg(at("game.o"));
    run(c, cancel)?;
    let mut c = lld();
    /* the driver asks for functions that it can do without; the console would take them for missing ones */
    c.current_dir(kit).arg("@link.txt").args(["-z", "nodynamic-undefined-weak"]).arg(at("game.o")).arg("@link-end.txt").arg("-o").arg(at("title.elf"));
    run(c, cancel)?;
    let mut c = command(&tool);
    c.current_dir(kit).args(["link", "--in"]).arg(at("title.elf")).arg("--out").arg(at("eboot.elf"));
    c.args(["--stub-dir", "stubs", "--stub", "libSceAgc.so", "--stub", "libSceAgcDriver.so", "--module-sdk", "0x02000009", "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"]);
    run(c, cancel)?;
    let mut c = command(&tool);
    c.args(["self", "--sign", "--in"]).arg(at("eboot.elf")).arg("--out").arg(at("eboot.bin")).args(["--magic", "0x1D3D154F"]);
    run(c, cancel)?;
    let mut c = command(&tool);
    c.args(["self", "--inspect", "--file"]).arg(at("eboot.bin"));
    run(c, cancel)?;
    for folder in ["sce_sys", "sce_module"] {
        let (from, to) = (kit.join("title").join(folder), out.join(folder));
        fs::create_dir_all(&to).map_err(io(&to))?;
        for file in fs::read_dir(&from).map_err(io(&from))?.flatten() {
            fs::copy(file.path(), to.join(file.file_name())).map_err(io(&to))?;
        }
    }
    let part = out.join("eboot.part");
    fs::copy(at("eboot.bin"), &part).map_err(io(&part))?;
    fs::rename(&part, out.join("eboot.bin")).map_err(io(out))?;
    if std::env::var_os("FGO_RECOMP_KEEP").is_none() {
        let _ = fs::remove_dir_all(work);
    }
    Ok(())
}
