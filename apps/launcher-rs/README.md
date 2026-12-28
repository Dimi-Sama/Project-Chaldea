# The launcher of Project Chaldea

For Windows and Linux: one small executable. Mouse, keyboard and controller drive the same menu.

* `src/core/`: no window code. `launch` starts the runner and follows it from evidence (stderr milestones, exit code, session
  report); `config` / `settings` edit `launcher.cfg` and `launcher-qt.ini` key by key, because the in-game menu (F1) writes
  the same files; `masters` uses the runtime's own store (`src/runtime-rs`), so the save codec stays in one place.
* `src/profiles.rs`: `fgo-profiles`, the same slots from the command line, for scripts.
* `src/ui/`: the pages, painted with egui. The artwork is drawn by code; no game asset is used.
* The game's own menu creates and chooses Masters. The launcher labels, backs up and restores them.

Build and test: `sh scripts/build-launcher-rs.sh windows|linux|test`. `--start` presses Play at once (shortcuts);
`--screenshot <png> --page home|settings|masters|install|loading` draws a page without starting anything.
