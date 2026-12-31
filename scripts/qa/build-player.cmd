@echo off
rem The program for players (FGO_GAME_MODULE): no translated game inside. docs\BUILDING.md has what it needs.
rem   build-player.cmd [options of cmake --build, e.g. -j 8 --target ...]
rem With FGO_RELEASE=1: build\release-windows, the one to give out (nothing of this PC in it; local OPTIONS are not used, and only the program is built).
setlocal
if not defined VSINSTALLDIR call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set ROOT=%~dp0..\..
rem where things are on this PC (not in Git): FGO_DEPS, and OPTIONS for more -D options of cmake
if exist "%~dp0local.cmd" call "%~dp0local.cmd"
if defined FGO_RELEASE set OPTIONS=-DFGO_RELEASE=ON -DBUILD_TESTING=OFF
if defined FGO_RELEASE if not defined FGO_BUILD set FGO_BUILD=%ROOT%\build\release-windows
if defined FGO_RELEASE set PROGRAM=--target runtime-diagnostic-boot chaldea_dlss
if not defined FGO_DEPS set FGO_DEPS=%ROOT:\=/%/build/deps
set DEPS=%FGO_DEPS%
if not defined FGO_CLANG set FGO_CLANG=C:/Program Files/LLVM/bin/clang-cl.exe
if not defined FGO_BUILD set FGO_BUILD=%ROOT%\build\player-windows
if not exist "%FGO_BUILD%\CMakeCache.txt" (
  cmake -S "%ROOT%" -B "%FGO_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_C_COMPILER="%FGO_CLANG%" -DCMAKE_CXX_COMPILER="%FGO_CLANG%" ^
    -DFGO_GAME_MODULE=ON -DFGO_BOOT_POOL_OPT=-O2 -DFGO_ENABLE_BOOT_TRANSLATED=ON -DFGO_ENABLE_OPENGL=ON -DFGO_ENABLE_VULKAN=ON -DFGO_LIFT_LOCAL_FLAGS=ON ^
    -DFGO_FSR1_ROOT="%DEPS%/fidelityfx-fsr1" -DFGO_FSR2_ROOT="%DEPS%/fidelityfx-fsr2" -DFGO_DLSS_ROOT="%DEPS%/nvidia-dlss-310.9.16" -DFGO_FFX_ROOT="%DEPS%/fidelityfx-sdk-2.4.0" -DFGO_GLSLANG="%DEPS%/glslang-16.6.0/bin/glslang.exe" ^
    -DFGO_SDL3_ROOT="%DEPS%/SDL3-3.4.18/install-full" -DSDL3_DIR="%DEPS%/SDL3-3.4.18/install-full/cmake" ^
    -DFGO_VULKAN_HEADERS="%DEPS%/headers-1.3.290/Vulkan-Headers-b379292b2ab6df5771ba9870d53cf8b2c9295daf/include" ^
    -DFGO_CARGO="%DEPS%/rust/cargo/bin/cargo.exe" -DFGO_RUSTUP_HOME="%DEPS%/rust/rustup" -DFGO_CARGO_HOME="%DEPS%/rust/cargo" %OPTIONS% || exit /b 1
)
cmake --build "%FGO_BUILD%" %PROGRAM% %* || exit /b 1
