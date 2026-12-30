# Project Chaldea

Fate/Grand Order Arcade as a native program for Windows and Linux. The game's code is recompiled, not emulated: the launcher
translates your own `ago.exe` to C on your PC, compiles it, and runs it on a runtime written mostly in Rust.

> [!NOTE]
> **The project is paused for now.** I am busy making [Liftoff, the Orbitals PC recomp](https://github.com/Dimi-Sama/OrbitalsPCRecomp),
> stable. Work on Project Chaldea will go on after that.

![A battle in Orleans](docs/images/battle.jpg)

**There is no game here.** Neither this repository nor the program it builds contains the game's code, files, sound or saves; the
only pictures of it are the screenshots on this page. You need your own copy of version **11.51**.

## The story

This was my first recompilation project. It started in C and C++, and has since been rewritten in Rust: the launcher, the
recompiler and most of the runtime. Some C and C++ is left, mainly the part that starts the game's code.

## Screenshots

| The launcher | Its settings |
| --- | --- |
| ![The launcher](docs/images/launcher.jpg) | ![The launcher's settings](docs/images/launcher-settings.jpg) |

| The menu in the game | The team |
| --- | --- |
| ![The menu in the game](docs/images/menu.jpg) | ![Choosing the team](docs/images/team.jpg) |

| The map of Orleans | A Noble Phantasm |
| --- | --- |
| ![The map of Orleans](docs/images/map.jpg) | ![A Noble Phantasm](docs/images/noble-phantasm.jpg) |

![The end of a battle](docs/images/clear.jpg)

The game is shown with the English translation by scooby.

## Playing

1. Start the launcher.
2. Give it your game: choose the folder, or a zip, rar or 7z (you can also drop it on the window). It is only read, never changed.
3. The launcher checks that it is version 11.51 and recompiles it for your PC. That takes some minutes, once.
4. Press Play, and choose or create your Master in the game's menu.

On a PS5 that already runs homebrew: [docs/PS5.md](docs/PS5.md) (experimental).

There is no public release yet.

## What works

- Windows 10 / 11 and Linux x86-64 (tried on a Steam Deck), with Vulkan 1.3.
- An experimental version for a PS5 that runs homebrew, tried on one console: your PC makes it from your copy ([docs/PS5.md](docs/PS5.md)).
- Local Masters with their own saves and backups, first summon, Grand Order battles, results.
- A target of 60 to 180 images per second (the game itself keeps its 60 steps), up to 3840x2160, FSR and DLSS (the launcher downloads DLSS and FSR 4.1 / 3.1 from NVIDIA and AMD when you choose them; FSR 4.1 also on Linux and the Steam Deck), keyboard, mouse and gamepad, also in the game's touch menus.
- The menus in English, with the FGOAC scooby pack, which the launcher gets from its own page.

Not kept yet when you close the game: the QP and materials won in quests. Quests, Master level and cards are kept.  
The first start of the game can take most of a minute on Windows, because its antivirus reads thousands of files.

Not there: online play, the arcade network, cards, payments. The runtime does not imitate the services of the cabinet that
protect it; what a local player needs is answered locally.

## Building

See [docs/BUILDING.md](docs/BUILDING.md); how the recompilation works is in [docs/RECOMPILE.md](docs/RECOMPILE.md).

| Folder | |
| --- | --- |
| `apps/launcher-rs` | the launcher (Rust) |
| `apps/recomp-rs` | the recompiler: `ago.exe` to C to a library (Rust, with Ghidra's SLEIGH) |
| `modules/dlss` | the DLSS module (MIT), the one part linked with NVIDIA's code; loaded when present |
| `modules/fsr4` | the FSR 4 module for Linux (MIT, fsr4up-vk by auz466); loaded when present |
| `src/runtime-rs` | the runtime (Rust): saves, services, window, sound, input, Vulkan renderer, what the game's code runs on |
| `src/guest`, `src/runtime`, `src/render`, `src/core`, `src/native` | the C interfaces, what is still C++, and the C and C++ versions that the Rust ones are tested against |
| `tests` | tests; most of them run the C and the Rust version of a module side by side |

## Thanks

- **Cloud23333** and the Three Colors group, for their work on running the game on a PC.
- **scooby**, for the English translation, FGOAC scooby. It is not part of this repository.
- **mihawk-99**, BlackBearReloaded and the PS5 payload SDK's authors: the PS5 version stands on their work.
- Ghidra (SLEIGH), LLVM, SDL, glslang, ash, AMD FidelityFX and NVIDIA DLSS.

## Licence

GNU General Public License, version 3 ([LICENSE](LICENSE)), with a permission to combine it with NVIDIA DLSS, AMD's FSR libraries and unRAR;
[THIRD-PARTY.md](THIRD-PARTY.md) has that and the licences of what is used. How to help: [CONTRIBUTING.md](CONTRIBUTING.md).

This is a fan project, not affiliated with or endorsed by TYPE-MOON, Aniplex, Lasengle or SEGA. The game shown in the screenshots
belongs to them; those pictures are not under the licence above.
