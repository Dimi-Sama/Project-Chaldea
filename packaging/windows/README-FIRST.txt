PROJECT CHALDEA (Windows 10 / 11)
=================================

To play:

  1. Extract this whole folder where you like (not inside the game's folder).
  2. Double-click   "Project Chaldea.bat"
  3. The first time, press "Choose the game folder", or "Choose an archive" for a zip, rar or 7z (you can also drop
     either on the window). Version 11.51 is needed. What you give is only read, never changed.
     The launcher then recompiles the game for your PC. This takes a few minutes, once, and can be interrupted.
  4. Press "Play". The first start takes longer than later ones.

The game opens thousands of files when it starts. With the antivirus of Windows this can take most of a minute.

You need a graphics card with Vulkan 1.3 and a recent driver.

NVIDIA DLSS and AMD FSR 4.1 / 3.1: choose one once in the launcher's Settings. The launcher then downloads its files (36 to
59 MB) from the official GitHub page of NVIDIA or AMD, checks them, and keeps them in isolated\upscalers. Without them, or
without internet, the game plays the same; FSR 1 and FSR 2 are included. With FGO_NO_UPSCALER_DOWNLOADS=1 the launcher
downloads nothing for upscaling. These files belong to NVIDIA and AMD.

Everything that is written is in the folder "isolated", here:

  saves / Masters      isolated\profiles
  settings             isolated\config
  session logs         isolated\sessions

The launcher updates itself in this folder: it downloads a new version from the project's GitHub page and puts it in place
at the next start. "isolated" is not touched. It then says "Prepare the game" once more if the new version needs it.
Settings > Language and more > Launcher updates: Stable, Beta or Off.

This is an unofficial fan project. There is no game in this package: you need your own copy. The recompiled game stays
on your PC; do not give it to others. Licences: the folder "licenses".
