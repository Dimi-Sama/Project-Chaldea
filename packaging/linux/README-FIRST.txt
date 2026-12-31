PROJECT CHALDEA (Linux)
=======================

To play (no terminal needed):

  1. Extract this archive (right-click it in Dolphin -> Extract -> "Extract archive here", or open it in Ark).
  2. Open the extracted folder and double-click   "Project Chaldea"
     (if KDE asks, choose "Execute" / "Launch").
  3. The first time, press "Choose the game folder", or "Choose an archive" for a zip, rar or 7z (you can also drop
     either on the window). What you give is only read, never changed; an archive is unpacked beside your saves.
     The launcher then recompiles the game for your PC. This takes a few minutes, once, and can be interrupted.
  4. Press "Play". A loading screen shows while the game starts (the first start takes longer, later ones
     reuse the compiled shaders) and closes by itself when the game's own main menu is ready. Choose or create
     your Master there; the launcher never picks one for you.
  5. In the game, F1 (or Start on a controller) opens the Settings: Graphics page = Native, DLSS Quality /
     Balanced / Performance, DLAA, FSR 2, dynamic resolution; Display page = output resolution (a change needs a
     restart of the game), Advanced = what the game is really rendering.

After the first start the launcher also appears in your application menu (one file in ~/.local/share/applications).

What this package needs from your system (it never installs or replaces anything):
  * a working Vulkan driver (NVIDIA proprietary driver for DLSS / DLAA; AMD and Intel work with FSR 2 or native),
  * a normal Wayland or X11 desktop with OpenGL, and libudev (part of systemd) for controllers. If a library is missing
    the launcher says so in a window.

NVIDIA DLSS: choose it once in the launcher's Settings. The launcher then downloads NVIDIA's own file (59 MB) from NVIDIA's
GitHub page, checks it, and keeps it beside your saves. DLSS and DLAA then appear in the game's Graphics menu when NVIDIA's
NGX really starts on your GPU; otherwise the game keeps its own anti-aliasing and FSR 2, and the Advanced page says why.
That file is NVIDIA's, under the licence in share/licenses/NVIDIA-DLSS-SDK-LICENSE.txt; DLSS is for NVIDIA GPUs only.
FSR 1 and FSR 2 are included. With FGO_NO_UPSCALER_DOWNLOADS=1 the launcher downloads nothing for upscaling.

Where things are kept (your own folders, never inside the game folder):
  saves / Masters        ~/.local/state/fgo-arcade-portable/profiles
  recompiled game        ~/.local/state/fgo-arcade-portable/game-code  (an unpacked archive: .../game)
  session logs           ~/.local/state/fgo-arcade-portable/build/boot-p2
  launcher settings      ~/.config/fgo-arcade-portable
  downloaded DLSS file   ~/.local/state/fgo-arcade-portable/upscalers
  shader cache           ~/.cache/fgo-arcade-portable/shaders

The launcher updates itself where it is: it downloads a new version from the project's GitHub page and puts it in place at the
next start. Your own folders above are not touched. Settings > Language and more > Launcher updates: Stable, Beta or Off.

This package contains no game code and no game files. You need your own copy of the game (version 11.51).
The scripts in this folder (fgo-check.sh, fgo-play.sh, ...) are engineering tools for diagnostics; you do not need them.
