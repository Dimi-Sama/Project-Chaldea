# Project Chaldea on a PS5

**Experimental.** This is for a PS5 that **already runs homebrew**. This page does not explain how to get there, and an up-to-date
console from the shop cannot do it. Do not update your console for this.

Nothing of the game is in the kit. Your own PC makes the PS5 version from **your own copy** of the game, version **11.51**.

## What you need

- A PS5 that starts homebrew titles from `/data/homebrew` (with ShadowMountPlus, for example) and has an FTP server.
- A PC with Windows 10 or 11, and Project Chaldea for Windows.
- Your copy of FGO Arcade 11.51.
- About 27 GB free on the console. On the PC, nothing more if everything is on the same disk (NTFS); otherwise 27 GB there too.

## 1. On the PC: the game

1. Unpack `Project-Chaldea-…-Windows.zip` and start `Project Chaldea.bat`.
2. Choose your game: the folder, or a zip, rar or 7z. Wait until it is ready.
3. For English texts: in the launcher's Settings, set "Game language" to English, and wait until the English pack is installed. Otherwise the game
   is in Japanese.
4. Best start the game once on the PC. If it does not work there, it will not work on the console.

## 2. On the PC: the PS5 version

1. Unpack `Project-Chaldea-…-PS5-kit.zip` **into the same folder**, the one with `Project Chaldea.bat`. Both have to be of the same version.
2. Double-click `Make the PS5 version.bat`. It took two and a half minutes on a fast laptop; a slower PC takes longer.
3. You get the folder `PS5\PPSA99414`.

That folder holds the game: **it is for you only, never give it to others.** On the same disk its files are the ones of your copy under a
second name, so do not edit them there.

## 3. To the console

1. Start the FTP server of your console, and close any game.
2. With an FTP program (FileZilla, for example), copy the whole folder `PPSA99414` to `/data/homebrew/`. Transfer type: binary.
   There are thousands of files. A cable is much faster than Wi-Fi.
3. "Project Chaldea" then appears on the home screen. If it does not, start your homebrew loader again.

## Playing

- The first start takes longer. Choose or create your Master in the first menu. The Aime card part is automatic.
- **Menus:** the d-pad or the left stick moves a gold frame, Cross presses, Circle goes back, the right stick moves a list, L1 and R1
  change the page. The touch pad works as a mouse: slide to move, press to touch.
- **Battle:** left stick moves, Square attacks, Cross dashes and evades, Circle changes the target, hold Triangle for the Noble Phantasm.
  Skills and command cards: the touch pad, or hold L2 and use the right stick and Cross.
- **Options** opens the settings, with the frame rate display.

The picture is 3840x2160, at most 60 per second. Seen in one battle: about 60 with the 3D part at 1920x1080 (3D render scale 0.5), about 41 with
the 3D part at full 3840x2160 ("Native"). For a steady 60, choose a lower "3D render scale" on the Graphics page of the settings.

## Saves

They are in `/data/homebrew/PPSA99414/user/profiles`, one folder for each Master. **Deleting the title deletes them**: copy that folder to
your PC now and then. A Master of the PC is in `isolated\profiles`; copy its whole `m-…` folder over while the game is closed. Copy, do
not move, and never put one over another.

## A new version

Make the folder again with the new kit, then copy `eboot.bin`, `fgo.ini`, `sce_sys`, `sce_module`, `data` and `share` over the old ones. Leave `game`
and `user` alone.

## What is known

- Tried on **one** console, with firmware 14.00. Nobody has tried another one yet.
- FSR 2 ends the game, so the menu does not offer it. FSR 4 and DLSS are not there. The game's own anti-aliasing works.
- 120 pictures per second are not possible.
- The gamepad works in the game's menus since the kit of v0.1.5. With an older kit the gold frame is missing there: make the PS5 version again,
  and replace `eboot.bin`, `sce_sys` and `sce_module`. Your saves stay.

## If it does not start

- `user/latest.log` in the title's folder is the last start, `user/previous.log` the one before. Only these two are kept: copy them before you try again.
- No `latest.log` at all: a file is missing or damaged. Copy `eboot.bin`, `sce_sys` and `sce_module` again, in binary.
- "This is not game version 11.51" or a changed `ago.exe`: the original program of 11.51 is needed.

When you report a problem, say your firmware, your homebrew loader and where it stopped, and add the log. Never send the game's files,
`eboot.bin` or your saves.

## Thanks

The PS5 version stands on [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan), PS5_Mesa, PS5_PayloadSDK and PS5_VulkanTemplate by mihawk-99, on Mesa's
RADV, on the [payload SDK](https://github.com/ps5-payload-dev/sdk) by John Törnblom and others, and on ps5-native-app-boilerplate by BlackBearReloaded.
Project Chaldea is a fan project, not affiliated with Sony, SEGA, TYPE-MOON, Aniplex or Lasengle. Everything here is at your own risk.
