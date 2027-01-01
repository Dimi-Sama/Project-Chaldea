<p align="center"><img src="docs/images/banner.svg" alt="Project Chaldea: Fate/Grand Order Arcade as a native program" width="100%"></p>

<p align="center">
  <img alt="Windows 10 / 11" src="https://img.shields.io/badge/Windows-10%20%2F%2011-2f5da8?style=flat-square">
  <img alt="Linux and Steam Deck" src="https://img.shields.io/badge/Linux-Steam%20Deck-2f5da8?style=flat-square">
  <img alt="PS5: experimental" src="https://img.shields.io/badge/PS5-experimental-c9a85c?style=flat-square">
  <img alt="Game version 11.51" src="https://img.shields.io/badge/game-11.51-8fc8ff?style=flat-square">
  <img alt="Rust" src="https://img.shields.io/badge/Rust-mostly-b7410e?style=flat-square">
  <a href="LICENSE"><img alt="GPL-3.0" src="https://img.shields.io/badge/licence-GPL--3.0-555?style=flat-square"></a>
</p>

<p align="center">
  <a href="#playing">Playing</a> · <a href="#what-we-added">What we added</a> · <a href="#status">Status</a> · <a href="docs/PS5.md">PS5 guide</a> ·
  <a href="docs/STEAM-DECK.md">Steam Deck</a> · <a href="CHANGELOG.md">Changes</a> · <a href="docs/BUILDING.md">Building</a>
</p>

**Fate/Grand Order Arcade as a native program.** The game's code is recompiled, not emulated: the launcher translates your own `ago.exe` to C on
your PC, compiles it, and runs it on a runtime written mostly in Rust, with a Vulkan renderer of its own.

![A battle in Orleans](docs/images/battle.jpg)

> [!TIP]
> **What's new in 0.1.4**
> - The gamepad works in the game's menus in every resolution: Steam Deck, 1440p and 4K too
> - The launcher shows what is new before it updates
> - Since 0.1.3: skill levels and looks of your Servants stay after Load Deck
>
> [All changes](CHANGELOG.md)

> [!IMPORTANT]
> **There is no game here.** Neither this repository nor the program it builds contains the game's code, files, sound or saves; the only pictures
> of it are the screenshots on this page. You need your own copy of version **11.51**.

> [!NOTE]
> **The project is paused for now.** I am busy making [Liftoff, the Orbitals PC recomp](https://github.com/Dimi-Sama/OrbitalsPCRecomp), stable.
> Work on Project Chaldea will go on after that.

## Playing

Download it from [the latest release](https://github.com/Dimi-Sama/Project-Chaldea/releases/latest): Windows, Linux / Steam Deck, and the PS5 kit. On Linux take the
AppImage: one file, nothing to unpack. Then:

1. Windows: unpack it and start `Project Chaldea.bat`. Linux: allow the AppImage to run (Properties, Permissions) and open it.
2. Give it your game: the folder, or a zip, rar or 7z. You can also drop it on the window. It is only read, never changed.
3. The launcher checks that it is version 11.51 and recompiles it for your PC. That takes some minutes, once.
4. Press Play, and choose or create your Master.

The launcher updates itself in the same folder, after showing you what is new: your saves, settings and recompiled game stay. In Settings > Language and more you can
choose Beta to get new things earlier, or Off.

The packages also carry the setup file for [RecompLauncher](https://recomplauncher.com): it asks for your game, recompiles it and
plays it, without our launcher's window.

On a PS5 that already runs homebrew, your PC makes the PS5 version from the same copy: [docs/PS5.md](docs/PS5.md).

## What we added

None of this is in the arcade game.

**Picture**
- Up to 3840x2160, and frame-rate targets from 60 to 180 (above 60 is experimental). The game itself keeps its 60 steps a second, so its speed does not change.
- NVIDIA DLSS and AMD FSR 4.1 / 3.1, which the launcher downloads from NVIDIA and AMD when you choose them, and FSR 1 and 2. FSR 4.1 also on Linux and the Steam Deck.
- A choice of 3D resolution, shadows, bloom, depth of field, motion blur and anti-aliasing.

**Controls**
- The touch menus with a gamepad: a gold frame goes from button to button.
- A pointer on the right stick for skills, and the PS5's touch pad as a mouse.
- Keyboard and mouse, and your own bindings.

**In the game**
- A main menu of our own, with up to 32 Masters, each with its own saves and backups.
- Names in Latin letters, not only Japanese ones.
- The first summon, quests and results without the arcade's network.
- You choose the cards that the machine reads, with their pictures (F3, or Start then A).
- The battle tutorial shows the buttons of your gamepad, or your keys and mouse.
- A settings menu over the game (F1 or Start), and a frame-rate display that also shows the real 3D resolution.

**Around it**
- A launcher that takes a folder or an archive and does the rest.
- The English texts by scooby, downloaded from their own page, checked and kept up to date.
- Settings that stop the game from starting are taken back at the next start.

## Screenshots

| Our main menu | The touch menus with a gamepad |
| --- | --- |
| ![The main menu over the title picture](docs/images/menu.jpg) | ![A gold frame around Grand Order](docs/images/gamepad.jpg) |

| On a PS5 | A Noble Phantasm |
| --- | --- |
| ![A battle on a PS5 with the frame-rate display](docs/images/ps5.jpg) | ![A Noble Phantasm](docs/images/noble-phantasm.jpg) |

<details>
<summary><b>More: the launcher, the team, the map, the end of a battle</b></summary>

| The launcher | Its settings |
| --- | --- |
| ![The launcher](docs/images/launcher.jpg) | ![The launcher's settings](docs/images/launcher-settings.jpg) |

| The team | The map of Orleans |
| --- | --- |
| ![Choosing the team](docs/images/team.jpg) | ![The map of Orleans](docs/images/map.jpg) |

![The end of a battle](docs/images/clear.jpg)

</details>

The game is shown with the English translation by scooby.

## Status

| | State | Seen in battle |
| --- | --- | --- |
| **Windows 10 / 11** | Playable, from a new Master to battles and results | about 120 FPS on a laptop with an RTX 5070 |
| **Steam Deck** | Playable, also in Gaming Mode | about 54 FPS at 1280x720 with FSR in Performance, 46 without |
| **Other Linux PCs** | Should work with Vulkan 1.3 | not tried yet |
| **PS5** (with homebrew) | Experimental, tried on one console | 4K picture: about 60 FPS with the 3D part at 1080p, about 41 at full 4K |

These are numbers from single runs on our own machines, not promises for yours.

**Known**
- In the shop, only "Summon Item Exchange" sells something. The event, Holy Grail Casting and Fatal Cards pages are empty.
- No multiplayer. It is planned, once the game works properly alone.
- The first start can take most of a minute on Windows, because its antivirus reads thousands of files.
- FSR 2 does not work on the PS5.

**Not there, and not planned:** the official servers, the arcade network, cards, payments. The runtime does not imitate the services of the cabinet that
protect it; what a local player needs is answered locally.

## How it works

```mermaid
flowchart LR
  A["Your copy of the game<br/>ago.exe 11.51"] --> B["Recompiler<br/>x86-64 to C"]
  B --> C["Compiler<br/>clang, on your PC"]
  C --> D["Your game library"]
  D --> E["Runtime<br/>Rust and Vulkan"]
  F["The game's files<br/>only read"] --> E
  E --> G["Windows, Linux, PS5"]
```

[docs/RECOMPILE.md](docs/RECOMPILE.md) has the details.

## The story

This was my first recompilation project. It started in C and C++, and has since been rewritten in Rust: the launcher, the recompiler and most of the
runtime. Some C and C++ is left, mainly the part that starts the game's code.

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
