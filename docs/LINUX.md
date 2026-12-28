# Linux

The program for players needs x86-64, glibc 2.25 or later, a Vulkan 1.3 driver and an X11 or Wayland desktop (it shows itself
through X11 / XWayland). It was tried on a Steam Deck with SteamOS; other systems were not tried yet.

## Playing

Unpack the archive, open `Project Chaldea`, and give it your game, as `README-FIRST.txt` says. Without a window:

```sh
bin/fgo-launcher-rs --prepare "/path/to/the game's folder or archive"
./fgo-play.sh --game "/path/to/App"
```

`./fgo-play.sh --preflight` looks at the libraries and at Vulkan without starting anything, `./check-vulkan-features.sh` lists
the graphics cards and what they lack, and `./fgo-diagnostics.sh --run <folder>` collects logs without saves or names.

| What | Where |
| --- | --- |
| Masters, sessions, logs, the recompiled game | `~/.local/state/fgo-arcade-portable` |
| settings | `~/.config/fgo-arcade-portable` |
| shaders | `~/.cache/fgo-arcade-portable` |

The usual `XDG_*` variables move them. The folder of the game is only read.

Settings that a terminal can give: `FGO_RENDER_MODE=auto|hdtv720|hdtv1080|wqhd|uhd`, `FGO_VK_DEVICE=<number or name>`,
`FGO_GAMEPAD=auto|sdl3|none`, `FGO_INPUT_CONFIG=<file>` (see `portable-input.example.cfg`).

Start it from the desktop, not from SSH: the game asks for a priority for its sound that only a desktop session can give.

## Building

See `docs/BUILDING.md` in the sources.
