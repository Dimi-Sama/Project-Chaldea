# Linux

The program for players needs x86-64, glibc 2.34 or later (Ubuntu 22.04, SteamOS 3.4, Debian 12), a Vulkan 1.3 driver and an X11 or Wayland desktop (it shows itself
through X11 / XWayland). It was tried on a Steam Deck with SteamOS; other systems were not tried yet.

## Playing

The AppImage is one file: allow it to run (Properties, Permissions, or `chmod +x`), open it, and give it your game. It adds itself to
the applications menu. If it says that FUSE is missing, start it with `APPIMAGE_EXTRACT_AND_RUN=1`, or use the archive.
The launcher updates itself: the AppImage is replaced under the name it has, so shortcuts and Steam keep working.
Without a window: `--update`.

The archive has the same program: unpack it, open `Project Chaldea`, as `README-FIRST.txt` says. Without a window (with the
AppImage, write its name instead of `bin/fgo-launcher-rs`):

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
