//! The owned host runtime in Rust. Each module implements one existing C header of `src/runtime`, so callers do not
//! change; the C version stays as the reference its comparison test runs against.
pub mod arcade_blocks;
pub mod arcade_service;
pub mod arcade_storage;
pub mod audio_output;
pub mod blob;
#[cfg(feature = "engine")]
pub mod boot_display;
pub mod boot_files;
pub mod cabinet_service;
#[cfg(feature = "engine")]
mod control_hints;
pub mod cpu_topology;
pub mod devices;
pub mod digital_deck;
pub mod display_mode;
pub mod drs_controller;
#[cfg(feature = "engine")]
mod engine;
pub mod game_input;
pub mod gamepad;
#[cfg(feature = "engine")]
pub mod graphics;
#[cfg(feature = "engine")]
pub mod guest;
pub mod card_box;
pub mod card_master;
pub mod card_pictures;
pub mod host;
mod host_date;
pub mod language_pack;
pub mod local_chapter;
pub mod local_event;
pub mod local_growth;
pub mod local_issue;
pub mod local_master;
pub mod local_play;
pub mod local_present;
pub mod local_profile;
pub mod local_quest;
pub mod local_shop;
pub mod local_sortie;
pub mod local_summon;
pub mod master_create;
pub mod master_session;
#[cfg(feature = "engine")]
pub mod native;
pub mod network_state;
#[cfg(feature = "engine")]
pub mod overlay;
#[cfg(feature = "engine")]
mod overlay_cards;
#[cfg(feature = "engine")]
pub mod pc_frontend;
#[cfg(feature = "engine")]
pub mod portable;
#[cfg(feature = "engine")]
mod presentation;
pub mod profile_store;
#[cfg(feature = "engine")]
pub mod renderer_bridge;
#[cfg(feature = "engine")]
pub mod runtime;
#[cfg(feature = "sdl3")]
mod sdl3;
pub mod settings_store;
#[cfg(feature = "engine")]
pub mod shaders;
#[cfg(feature = "engine")]
pub mod startup_contract;
pub mod title_service;
#[cfg(feature = "engine")]
pub mod touch_focus;
pub mod ui_canvas;
pub mod virtual_lan;
#[cfg(feature = "engine")]
pub mod vulkan;
#[cfg(all(feature = "engine", feature = "sdl3"))]
pub mod window_sdl3;
#[cfg(all(feature = "engine", windows))]
pub mod window_win32;

/// `fgo_status` (src/core/portable.h).
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    Ok = 0,
    Invalid = 1,
    Unavailable = 2,
    DriverError = 3,
    IoError = 4,
}
impl Status {
    /// What a C function returned. A number the header does not know is a failure like any other.
    pub fn check(raw: u32) -> Result<(), Self> {
        match raw {
            0 => Ok(()),
            1 => Err(Self::Invalid),
            2 => Err(Self::Unavailable),
            3 => Err(Self::DriverError),
            _ => Err(Self::IoError),
        }
    }
}
impl From<Result<(), Status>> for Status {
    fn from(r: Result<(), Status>) -> Self {
        r.err().unwrap_or(Self::Ok)
    }
}
