# Runtime modules in Rust

The owned host runtime (`src/runtime`) is ported one module at a time. The game's own translated code stays generated C.

| Module | C header | State |
| --- | --- | --- |
| `language_pack` | `language_pack.h` | in use on Windows and Linux |
| `arcade_storage` | `arcade_storage.h` (the save file format) | in use on Windows and Linux |
| `local_master`, `local_issue` | same names | in use on Windows and Linux |
| `profile_store` | `profile_store.h` (Master slots, backups, lock) | in use on Windows and Linux |
| `card_master` | none: the game's own card table, read from the installation for `local_summon` | in use on Windows; builds on Linux |
| `local_profile`, `local_summon`, `local_sortie`, `local_quest`, `local_play`, `digital_deck` | same names | in use on Windows and Linux |
| `local_event` | `local_event.h` | in use on Windows and Linux |
| `host` | `host.h` (host files, atomic replacement, last error) | in use on Windows and Linux |
| `network_state`, `virtual_lan`, `cabinet_service`, `title_service`, `arcade_service` | same names | in use on Windows and Linux |
| `devices` (and the device service), `game_input`, `gamepad` (XInput, SDL3), `cpu_topology`, `display_mode`, `audio_output`, `runtime`, `boot_display` | same names, `guest.h` | in use on Windows and Linux |
| `ui_canvas`, `settings_store`, `overlay`, `drs_controller` | same names (`overlay/`, `drs/`) | in use on Windows and Linux |
| `master_create`, `master_session`, `pc_frontend` | same names (`frontend/`) | in use on Windows and Linux |
| `boot_files` | `boot_files.h` (the files the game sees) | in use on Windows and Linux |
| `portable` | `portable_mode.h`, `portable_bootstrap.h`, `portable_capabilities.h`, `portable_input.h` (`src/guest/boot`) | in use on Windows and Linux |
| `arcade_blocks`, `renderer_bridge`, `boot_files/bridge`, `startup_contract` | `arcade_blocks.h`, `renderer_bridge.h`, `file_bridge.h`, `startup_contract.h` (`src/guest/boot`) | in use on Windows and Linux |
| `guest` | `thread_primitives.h`, `worker_host.h`, `atomic_memory.h`, `executor/guest_sync.h` (`src/guest/boot`); two small C++ files give it the C++ names and catch C++ exceptions | in use on Windows and Linux |
| `guest/crt` | `executor/guest_crt.h`, `executor/guest_stdio.h` (`src/guest/boot`), through a C++ file for their names | builds on both; Linux always uses it, Windows with `FGO_OWNED_RUNTIME=1` |
| `guest/eh`, `guest/jumps`, `guest/errors` | `executor/guest_eh.h`, `guest_nlj.h`, `guest_msvcp.h` | in use on Windows and Linux |
| `guest/streams` | `executor/guest_streams.h`, instead of `guest_msvcp_streams.inc` | with `guest/crt` |
| `guest/drawing` | `indexed_diagnostic.h`, `indexed_snapshot.h` (`src/guest/boot`) | in use on Windows and Linux |
| `guest/regions`, `guest/program` | `indexed_probe_win32.h`, `src/guest/host_image.h` | in use on Windows; Linux keeps `indexed_probe_win32.cpp` and `host_image_posix.c` |
| `guest/files` | `guest_files.h` (`src/guest/boot/executor`) | in use; `guest_files.inc` without the Rust library |
| `guest/buffers` | `guest_buffers.h` (`src/guest/boot/executor`): the buffers that the game makes on the device | in use; `guest_buffers.inc` without the Rust library |
| `guest/cadence` | `guest_cadence.h` (`src/guest/boot/executor`) | in use; `guest_cadence.inc` without the Rust library |
| `guest/camera` | `guest_camera.h` (`src/guest/boot/executor`): the log of the cameras, and the one between two steps of the game | in use; `guest_camera.inc` without the Rust library |
| `guest/commands` | `guest_commands.h` (`src/guest/boot/executor`): the game's graphics commands on their way to the renderer | in use; `guest_commands.inc` without the Rust library |
| `guest/controls` | `guest_controls.h` (`src/guest/boot/executor`): the player's keys, pointer and gamepad on their way to the menus or to the game's record of its controls | in use; `guest_controls.inc` without the Rust library |
| `guest/layer` | `guest_layer.h` (`src/guest/boot/executor`): the life of the settings menu, the FPS counter and the PC's menu, what the settings change at once, the numbers of every image | in use; `guest_layer.inc` without the Rust library |
| `guest/windows` | `guest_windows.h` (`src/guest/boot/executor`): the PC's menu and the settings as windows of the game, built with its own 2D code | in use; `src/guest/boot/pcui/guest_windows.inc` without the Rust library |
| `guest/answers` | `guest_answers.h` (`src/guest/boot/executor`): the system's small answers (arithmetic, byte copies, the start of the program, services that are not there, the message loop) | in use; `guest_answers.inc` without the Rust library |
| `guest/witness` | `guest_witness.h` (`src/guest/boot/executor`): what is told about a run (the tutorial as the game judges it, memory, resources, uniform ranges, receipts) | in use; `guest_witness.inc` without the Rust library |
| `guest/patches` | `guest_patches.h` (`src/guest/boot/executor`): what is changed in the mapped image (language pack, PC labels, 3840x2160) | in use; `guest_patches.inc` without the Rust library |
| `guest/binding` | `guest_binding.h` (`src/guest/boot/executor`): the functions of the system that the game may reach, its modules and its environment | in use; `guest_binding.inc` without the Rust library |
| `guest/closing` | `guest_closing.h` (`src/guest/boot/executor`): what the log says of the sound cues while the game closes | in use; `guest_closing.inc` without the Rust library |
| `guest/creation` | `guest_creation.h` (`src/guest/boot/executor`): a new Master from the PC's creation screen, the way back to its menu | in use; `guest_creation.inc` without the Rust library |
| `guest/frames` | `guest_frames.h` (`src/guest/boot/executor`): the pace of the images, the log of their times | in use; `guest_frames.inc` without the Rust library |
| `guest/journal` | `guest_journal.h` (`src/guest/boot/executor`): the functions as they were first entered, the files asked for, and the report of a session | in use; `guest_journal.inc` without the Rust library |
| `guest/watch` | `guest_watch.h` (`src/guest/boot/executor`): what the log tells about the game's screens, its start, its errors and its shutdown | in use; `guest_watch.inc` without the Rust library |
| `guest/player` | `guest_player.h` (`src/guest/boot/executor`): the unattended player of the test battles, its lessons and its steering | in use; `guest_player.inc` without the Rust library |
| `guest/scale` | `guest_scale.h` (`src/guest/boot/executor`): the size of the 3D scenes, the upscalers' presets and the game's TAA switch | in use; `guest_scale.inc` without the Rust library |
| `guest/gestures` | `guest_gestures.h` (`src/guest/boot/executor`): what touches the screen in the player's place (title, "continue", the tests' scripts) | in use; `guest_gestures.inc` without the Rust library |
| `guest/menu` | `guest_menu.h` (`src/guest/boot/executor`): the PC's menu inside the game, what it asks of the saves, the loading screen, the Master that the game's registration made | in use; `guest_menu.inc` without the Rust library |
| `guest/session` | `session.h` (`src/guest/boot/executor`): the program itself, from its settings to its exit code; `session.c` runs the game and writes the report, `experiments/real-boot/whole_main.c` is the C version | in use on Windows; builds on Linux |
| `guest/play` | `guest_play.h` (`src/guest/boot/executor`): what a local player is answered with (reader, login, summon, sortie, quests, deck, end) | in use; `guest_play.inc` without the Rust library |
| `guest/handles` | `guest_handles.h` (`src/guest/boot/executor`) | in use; `guest_handles.inc` without the Rust library |
| `guest/snapshot` | `guest_snapshot.h` (`src/guest/boot/executor`): the lists of a multi-draw, copied out of the game's memory once | in use; `guest_snapshot.inc` without the Rust library |
| `guest/sound` | `guest_sound.h` (`src/guest/boot/executor`) | in use; `guest_sound.inc` without the Rust library |
| `guest/threads` | `guest_threads.h` (`src/guest/boot/executor`) | in use; `guest_threads.inc` without the Rust library |
| `guest/timing` | `guest_timing.h` (`src/guest/boot/executor`): `FGO_TIMING=1`, when the parts of the game's loop, its tasks and its skeleton uploads run | in use; `guest_timing.inc` without the Rust library |
| `guest/locks` | `guest_locks.h` (`src/guest/boot/executor`) | in use; `guest_locks.inc` without the Rust library |
| `guest/network` | `guest_lan.h` (`src/guest/boot/executor`) | in use; `guest_lan.inc` without the Rust library |
| `guest/game_module` | `game_module.h` (`src/guest/boot`): loads the translated game, a library of its own | in use; `game_module.cpp` without the Rust library |
| `native` | `src/native/core/native_registry.h`: functions of the game that are served here instead of translated (the session of a standalone player, the particles' records, the watched start-up functions) | in use; the C++ files without the Rust library. Not taken over: the arcade economy (`FGO_SESSION=arcade` is the game's own code), `promoted.cpp`, `grid_sample.cpp`, `image_page_census.cpp` |
| `graphics` | `portable.h`, `formats.h`, `graphics.h` (`src/core`) | in use on Windows and Linux |
| `window_win32` | `window_win32.h` (`experiments/renderer-001`) | in use on Windows |
| `window_sdl3` | the SDL3 window of `vk_window.h` | on Windows with `FGO_HOST_WINDOW=sdl3`; the only one on Linux |
| `shaders` | `vk_glsl.h`, `vk_spirv_int64.h`, `vk_spirv_inputs.h` (`src/render/vulkan`) | in use on Windows and Linux |
| `vulkan` | parts of `vk_internal.h`: the choice and creation of the device, its memory, the upload ring, the submissions, the game's buffers, the game stream's thread, the command recorder, the overlay's compositor, the presentation scaler, the window's pictures and the presentation; of the guest executor (`vk_gl.h`), the images (formats, pixels, uploads, views), the objects (textures, samplers, texture handles), the shaders and programs (linking, uniforms, pipelines), the commands that only change state, the draws, the passes, what watches the frames, and the frames themselves; the loader and the instance, and the diagnostics (call times, objects left, faults at release) | in use on Windows and Linux |

The launcher and its `fgo-profiles` (`apps/launcher-rs`) use the crate directly (`profile_store::Profiles`), without the C interface.
The C `apps/profiles/fgo_profiles.c` stays for developer builds and as the reference; packages carry the Rust one.
`game_archive.c` is not ported: only builds for other systems use it.

Cargo features, set by CMake: `engine` for the modules that call the C renderer's core (the launcher builds without them) and
`sdl3` for the SDL3 gamepads and sound.

`blob.rs` holds what the record formats share and the C storage interface.

Rules for a port:

1. The C header does not change; the Rust module exports the same functions. Callers are not touched.
2. The C file stays as the reference. `tests/<name>_compare.c` compares both on the same random, damaged and real inputs. It
   includes the C file under other names, or, for a group of files, CMake compiles them with `tests/<name>_c_names.h`
   (`save`: format, Master, issue, slots on disk; `records`: the other records; `host`; `services`; `drawing`; `program`; `network`; `devices`; `files`; `portable`; `bridges`; `threads`, `crt`, `eh` and `streams` (C++); `core`; `ui`: every
   menu, with its pixels). The module's own contract test runs against the Rust version.
   C++ callers keep their header too: `vk_glsl_rust.cpp` is it over the Rust functions, and `tests/shaders_compare.cpp` runs both
   translators on owned shaders, damaged ones and, given the `shaders` directory of a run, the game's (never committed).
   `vk_present_rust.cpp` does the same for `vulkan`; `tests/present_compare.cpp` runs both over a driver that writes down every call.
   `vk_backend_rust.cpp` is for the parts of the backend: the memory, with `tests/memory_compare.cpp`, the upload ring, the submissions, the game's buffers and the device's creation.
   `vk_gl_rust.cpp` is for the parts of the guest executor.
3. Logic is safe Rust; `unsafe` is only in the module's `ffi` part.
4. A structure shared with C names its padding (`zero`), so it stays zero as in C: callers may compare whole structures.
5. A status that comes back from C is received as a number and checked (`Status::check`), never as the Rust enum.
6. Read how callers use the structures, not only the header: the runner shortens the string list between parse and apply.

`cmake/fgo-rust.cmake` builds and links the library when `FGO_CARGO` is set (the scripts in `scripts/qa` set it). Without
it the C files are used.

Differences on purpose:

- `host` handles Windows paths longer than 260 characters and notes a save that could not be replaced; while a virus scanner
  holds a file, replacing it is tried again for a quarter of a second.
- The Rust `fgo-profiles` takes labels with any letter (the C one got them in the system's old code page), and
  `settings_store` finds its files below folders with accents.
- `guest/program` reads `FGO_OUTPUT_ROOT` as Windows keeps it: a folder with accents in its name is good (C got it in the system's
  old code page and refused it).
- `pc_frontend` asks the host about a name when the call that led to it is over, because the host may answer from inside.

- `shaders` keys its translation cache by the translator's own text and glslang's version, not by the time it was built: a new
  build with the same translator finds the old entries. glslang itself is C++ and stays (`vk_glslang.cpp`).
- A struct that contains itself is refused, in both versions, instead of overflowing the stack.
- The presentation scaler gives back a capture buffer that got no memory, in both versions, instead of keeping it unusable.

`vulkan` shares the C++ table of driver functions (`Funcs`) and reaches the rest of the C++ backend through a small view and a few
functions (`vulkan/gpu.rs`) until the backend is Rust too. The Vulkan types come from the `ash` crate (types only, feature `engine`).

`boot_registry.c` is not ported: only its own test uses it.

`guest/eh`, `guest/jumps` and `guest/streams`: the host may leave the game's code by a `longjmp` through these functions. They are plain
`extern "C"` (`C-unwind` would stop the program there) and hold nothing to clean up while the game's code or a hook runs.

Order from here: the rest of the executor (`src/guest/boot/executor`: `win32_posix.cpp`, `guest_runner.h`, `whole_boot.cpp`), piece by piece; then what is left of the Vulkan backend, which
is only the C++ `Device` that the pieces above share, and the vendors' upscalers.
