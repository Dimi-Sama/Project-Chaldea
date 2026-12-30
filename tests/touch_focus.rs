//! The unit tests of the gamepad's way through the game's menus, without the rest of the runtime:
//! `rustc --edition 2024 --test tests/touch_focus.rs -o <somewhere>/touch_focus && <somewhere>/touch_focus`
#![allow(dead_code)]
pub mod game_input {
    #[derive(Clone, Copy, PartialEq, Debug)]
    pub enum Direction {
        Up,
        Down,
        Left,
        Right,
    }
}
#[path = "../src/runtime-rs/src/guest"]
pub mod guest {
    pub mod places;
}
#[path = "../src/runtime-rs/src/touch_focus.rs"]
mod touch_focus;
