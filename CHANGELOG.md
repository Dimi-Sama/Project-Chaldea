# Changes

## 0.1.0 (not released yet)

The first version. It needs your own copy of the game, version 11.51.

**The program**
- A launcher that takes the game's folder, zip, rar or 7z, checks it, and recompiles it on your PC.
- Windows 10 / 11, Linux and Steam Deck. An experimental kit for a PS5 that runs homebrew: [docs/PS5.md](docs/PS5.md).
- The launcher, the recompiler and most of the runtime are written in Rust.

**The game**
- Masters on your PC, the first summon, Grand Order battles and results.
- A main menu of our own, with up to 32 Masters and backups of their saves.
- Names in Latin letters.
- English texts with scooby's pack.

**Picture**
- A Vulkan renderer, up to 3840x2160, with frame-rate targets up to 180 (above 60 is experimental).
- DLSS, FSR 4.1 / 3.1, FSR 2 and FSR 1.
- A settings menu and a frame-rate display over the game.

**Controls**
- Gamepad in the touch menus, with a gold frame on the chosen button; a pointer on the right stick; the PS5's touch pad as a mouse.
- Keyboard and mouse, with your own bindings.

**Known**
- The QP and materials won in quests are not kept when the game closes.
- FSR 2 does not work on the PS5.
