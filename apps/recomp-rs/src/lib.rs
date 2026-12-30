//! Translates the player's own `ago.exe` to C, without Ghidra: `docs/RECOMPILE.md`.
pub mod atomic;
pub mod compile;
pub mod console;
pub mod image;
pub mod lift;
pub mod map;
pub mod promote;
pub mod translate;

pub type Result<T> = std::result::Result<T, String>;
