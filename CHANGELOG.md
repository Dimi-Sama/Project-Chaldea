# Changes

## 0.1.6 (not released)

- **Clearer crash reports in RecompLauncher.** When the game closes with an error, the log now shows the exit code, the session folder, and the last 20 lines of `stderr.txt` (your home folder is replaced by `~`).
- **Add Servants and Craft Essences you do not have yet from the Cards screen** (F3, or Start then A): two new tabs, "+ Servants" and "+ Craft Essences", show missing cards. The first press shows a warning, the next adds the card for good and puts it in the deck if there is room. Page with LT / RT or Home / End.
- **Safer saves, backups, menus, and Linux stability.** Quest progress now holds up to 1,000 quests and no longer silently drops chapter unlocks past ~115 quests. Backups now include skipped chapters (`chapter.local`), notice progress beyond new cards, clean older files on restore, and the launcher can recover damaged Master slots into a new slot. Present Box rewards are no longer lost with 0 Servants in the deck, the Settings menu scrolls on small displays, Cards screen edge cases (scrolling hit-boxes, tab fitting at 175–200%, tiny windows, status timer) are fixed, Linux stack release/path checks are hardened, and launcher VSync/>60 FPS, `amd`, `follow`, and signal reporting match the runtime.
- **Duplicate cards (NP2–NP5 / MLB CE), base-only filter, and smoother Cards browsing.** On owned cards, the Cards screen now shows your copy count (`Owned: xN`) and lets you press **G** or **+ Copy** (with the same one-time warning) to add another copy for NP levels or Craft Essence limit breaks. On **+ Servants** and **+ Craft Essences**, **F** or **Base only** / **All prints** filters to base prints, and `.farc` archives are now cached in memory while browsing.
- **Launcher quality of life (FR/EN toggle, play time, save export/import, `Tab` navigation).** Switch the launcher between English and French in Settings (saved in `launcher.cfg`), view play time per Master, export/import saves (with an **Open folder** button on Masters), see the active `input_config` path, and switch tabs with **Tab** / **Shift+Tab**.
- **One-click bug reports in the launcher.** Click **Copy report** on the Home error banner (or **Installation > Bug report > Copy**) to copy a paste-ready report with version, system, settings, Vulkan driver, overlay hooks, crash lines, and the last 40 lines of `stderr.txt` (your home folder is replaced by `~`, and a copy is saved as `bug-report.txt`). `--play` failure reports now also include version and OS.

## 0.1.5 (2027-01-01)

- **The story goes on after Orleans.** The Demon God Pillar appears once the last quest of a chapter is cleared, and the next chapter opens
  after it. The game waited for its server to say that all players had brought the pillar down together.
- **"Skip: Singularity Restoration" works**: it opens everything up to the fifth singularity. It ended in a communication error.
- **Your chapters are there at once after a restart.** Before, Fuyuki had to be opened first to see Orleans again.
- **A new PS5 kit**, with everything since 0.1.1: the gamepad in the game's menus, the skills and looks that stay, and the chapters.

## 0.1.4 (2027-01-01)

- **The gamepad works in the game's menus in every resolution.** The gold frame found the buttons at 1920x1080 only: in 1280x720 (Steam
  Deck), 2560x1440 and 4K it was missing in the Terminal, the maps, Formation, the results and the summoning.
- **The launcher shows what is new before it updates itself**, and you choose: now or later. You see it from the next version on.

## 0.1.3 (2027-01-01)

- **Skill levels are no longer lost.** In 0.1.2, each time a deck was loaded, the skills that you had enhanced went back to level 1, and
  that was saved. The levels lost that way cannot be found again.
- **Servants keep their look after the deck is loaded**, and the support skill that you chose: they went back to the first ascension.
- **You choose how a Servant looks in battle**: Formation, the "i" of a card, then the tab "バトルキャラ" (Battle Character). The stages that the
  Servant has reached by ascending can be chosen, and the costumes that you have bought. The game kept this closed without its server. Your choice is kept after a restart.
- **A sharper picture on 1440p, 4K and ultrawide displays** (Windows): the resolution is now automatic, and the game draws at 2560x1440 on a
  display that has it. It drew at 1920x1080 on every display, stretched to fit. This needs more of the graphics card: when the game
  becomes slower, choose 1920x1080 in Settings > Graphics. 4K can be chosen there too.
- **The texts of the main menu and of the settings in the game are easy to read**: white letters had a light outline that ran into them.

## 0.1.2 (2026-12-31)

- **QP, materials and Servants are kept.** What you win in a quest is there after the battle and after a restart.
- **Servants can be enhanced**: levels, skills, ascension and Holy Grails. They kept showing "Communication failed" before.
- **The shop works**: Shop > Summon Item Exchange sells every enhancement material and Holy Grails for QP, and, in its second tab,
  the costumes of the Servants that you have. A costume is unlocked as soon as it is bought.
- **The Present Box works.** There is a gift for a new Master, and one for each quest that you clear; every tenth is a Holy Grail.
- **A Master can have 3,000 cards.** At 120 cards, no battle could be started any more.
- **Mash is with your cards after the tutorial.** Saves made before get her back when you log in.
- **You choose the cards of your deck** among those you have obtained, with their real pictures: press Start then A, or F3. The machine holds 30 cards; take or
  leave each one with a gamepad, the keyboard, the mouse or a finger. When you close the screen, the game loads the new deck at
  once. If you choose nothing, the deck has Mash and your newest cards (it had the oldest ones before).
- **The battle tutorial shows your own buttons**: those of your Xbox, PlayStation or Nintendo gamepad, or your keys and mouse, as
  they are bound, beside the cabinet's lever and buttons.
- Beta versions are built and published by GitHub from the branch `beta`.

## 0.1.1 (2026-12-31)

- **RecompLauncher support** on Windows and Linux: it asks for your game, recompiles it and starts it. The English texts, FSR 4.1
  and DLSS are ticks of its setup, and the main settings are on the game's page. The file in 0.1.0 had a mistake and was ignored.
- **An AppImage** for Linux and the Steam Deck: one file, nothing to unpack.
- **The launcher updates itself**, in the same folder: it downloads a new version, and puts it in place at the next start or when
  you choose "Restart into version". Saves, settings and the recompiled game stay, and nothing of the old version is left.
  Settings > Language and more > Launcher updates: Stable, Beta or Off. Beta versions are only for those who choose Beta.
- The Linux version needs glibc 2.34 or later to recompile the game (this was written wrongly before).

## 0.1.0 (2026-12-31)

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
