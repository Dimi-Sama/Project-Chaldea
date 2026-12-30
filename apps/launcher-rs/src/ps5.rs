//! Makes the folder to copy to a PlayStation 5 from the game that is set up in the launcher (core/ps5.rs).
//!   chaldea-ps5 [<folder to make it in>]     default: the folder PS5 of the package
use fgo_launcher::core::{
    config::{Config, Layout, clean},
    ps5,
};
use std::path::{Path, PathBuf};

fn main() -> std::process::ExitCode {
    let here = std::env::current_exe().ok().and_then(|p| p.parent().map(Path::to_owned)).unwrap_or_else(|| ".".into());
    let to = std::env::args_os().nth(1).map_or_else(|| clean(&here.join("../PS5")), PathBuf::from);
    let layout = Layout::new(&here, None);
    let made = Config::load(&layout).map_err(|e| format!("The settings cannot be read: {e}")).and_then(|cfg| ps5::make(&cfg, &layout, &to, &|line| println!("{line}")));
    match made {
        Ok(out) => {
            println!("\nReady: {}\nCopy this folder to /data/homebrew/ on your PS5 (docs/PS5.md, or README-PS5.txt here).", out.display());
            println!("It holds the game made from your copy: it is for you only, do not give it to others.");
            0.into()
        }
        Err(why) => {
            println!("\nNot made. {why}");
            1.into()
        }
    }
}
