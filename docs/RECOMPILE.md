# How the game is recompiled

## On the player's PC

The program we give out contains no game code. The player gives their own game to the launcher, as a folder or as a zip, rar
or 7z archive (button or drag and drop). The launcher then:

1. unpacks an archive into `<state>/game` (whole or not at all; the archive itself is kept);
2. checks that `ago.exe` is the original 11.51;
3. translates it to C with `apps/recomp-rs` (seconds), using SLEIGH and `maps/game-1151.map`, a list of addresses;
4. compiles it with the clang in `share/recomp` (minutes, as many parts at once as the free memory allows) into
   `<state>/game-code/<build>/fgo-game.dll`, which the runtime loads (`src/guest/boot/game_module.h`).

An interrupted preparation continues where it stopped. A new version of the launcher asks for it again only when the
translation, its headers or the compiler options changed (`compile::build_id`). Without a window:
`fgo-launcher-rs --prepare <folder|archive>`.

For developers: `scripts/build-recomp-rs.sh` builds `fgo-recomp`; `scripts/qa/build-player.cmd` builds the runtime without the
game, `scripts/package-windows-rs.sh` the folder to give out.

## When something changes

The one supported game is 11.51, `ago.exe` SHA-256 `852119518ebf1244ead307d1bd7e0ce5ce7a2efcd820136e03810419dd827240`.

| What changed | Recompile? |
| --- | --- |
| English pack (FGOAC scooby), textures, text, sound | No. The launcher updates the pack by itself |
| Launcher, runtime, renderer (`src/`, `apps/`) | Only the normal build |
| `ago.exe` itself (another version of the game) | Yes, all of the steps below |

The launcher reads the build from the header of `ago.exe` and refuses to start any other than 11.51.

FGOAC scooby's English set for 11.51 is `App/Localization/en-fgoac`. Its `fgoac-overrides.json` names the original each file
replaces: where the player's own file is another one, the launcher tells the runtime to keep it (`FGO_LANGUAGE_KEEP`).

## Another `ago.exe`

Done once, from 11.00 to 11.51: no new Ghidra analysis is needed when most of the program
stayed. All in `scripts/recomp`, with Python, `iced-x86` and `capstone`:

1. `build_match.py` pairs the functions of both programs, by their code and by their place in class tables.
2. `carry_map.py` moves the map; what changed or is new is followed in the new program (`flow.py`).
3. `carry_profile.py` moves the profile the compiler uses.
4. `game_tables.py` writes the three tables of names and addresses the runtime is built with
   (`src/guest/boot/executor/imports_table.h`, `gl_slots.h`, `boot_image_profile.h`).
5. `carry_source.py` moves the addresses in `src` and `tests`, once: a second run would move them twice. It lists the ones to
   look at by hand. `compare_functions.py` shows what changed in a function we name.
6. By hand: the header's date and size (`host_image.c`, `host_image_posix.c`, `program.rs`), ranges inside functions, and the
   launcher (`english.rs`, `game.rs`).
7. Build, run the test suite, then start, new Master, save and the Orleans battle.
