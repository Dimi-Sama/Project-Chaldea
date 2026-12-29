#!/bin/sh
# SDL3 for the Linux x86-64 build: the same pinned, verified source release as scripts/fetch-sdl3.sh (SDL3 3.4.18,
# SHA-256 checked there), built as a static library for x86_64-linux-gnu with the installed LLVM and the pinned sysroot
# (scripts/linux/fetch-sysroot.sh). Installs to build/deps/SDL3-<version>/install-linux.
#
#   sh scripts/fetch-sdl3.sh verify && sh scripts/linux/build-sdl3.sh
#
# Subsystems: video (X11, with Vulkan surfaces), audio (PipeWire, PulseAudio, ALSA; each loaded at run time if present; the sysroot's
# PipeWire headers are 0.3.65 from bullseye-backports), joystick / gamepad / HIDAPI / haptic / sensor, events. SDL loads every system library it uses with dlopen at run
# time, so the program needs none of them to start. Wayland is off in this cross build: SDL generates its Wayland
# protocol code with the wayland-scanner program, which is a Linux program; a build on the Linux machine itself
# (docs/LINUX.md) has it. Under a Wayland desktop the X11 backend runs through XWayland.
set -e
VERSION=3.4.18
ROOTU="$(cd "$(dirname "$0")/../.." && pwd)"
[ ! -f "$ROOTU/scripts/qa/local.sh" ] || . "$ROOTU/scripts/qa/local.sh" # where things are on this PC
DEPS="$(cd "${FGO_DEPS:-$ROOTU/build/deps}" && pwd)"; BASE="$DEPS/SDL3-$VERSION"
CMAKEBASE='/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake'
[ -f "$BASE/src/CMakeLists.txt" ] || { echo "no verified SDL3 source: run sh scripts/fetch-sdl3.sh first"; exit 1; }
FGO_DEPS="$DEPS" sh "$ROOTU/scripts/fetch-sdl3.sh" verify
export FGO_LINUX_SYSROOT="$(cygpath -m "$DEPS/linux-sysroot-bullseye-amd64")" # for pkg-config.py
SRCW="$(cygpath -m "$BASE/src")"; BUILDW="$(cygpath -m "$BASE/build-linux")"; PREFIXW="$(cygpath -m "${FGO_SDL3_PREFIX:-$BASE/install-linux}")"
"$CMAKEBASE/CMake/bin/cmake.exe" --fresh -S "$SRCW" -B "$BUILDW" -G Ninja \
    "-DCMAKE_MAKE_PROGRAM=$(cygpath -m "$CMAKEBASE/Ninja/ninja.exe")" \
    "-DCMAKE_TOOLCHAIN_FILE=$(cygpath -m "$ROOTU/cmake/linux-x86_64-clang.cmake")" \
    "-DPKG_CONFIG_EXECUTABLE=$(cygpath -m "$(command -v python)")" "-DPKG_CONFIG_ARGN=$(cygpath -m "$ROOTU/scripts/linux/pkg-config.py")" \
    "-DFGO_LINUX_SYSROOT=$FGO_LINUX_SYSROOT" \
    "-DCMAKE_C_FLAGS=\"-ffile-prefix-map=$(cygpath -m "$DEPS")=.\"" \
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$PREFIXW" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_DOCS=OFF \
    -DSDL_VIDEO=ON -DSDL_VULKAN=ON -DSDL_X11=ON -DSDL_X11_SHARED=ON -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_OFFSCREEN=OFF \
    -DSDL_AUDIO=ON -DSDL_PIPEWIRE=ON -DSDL_PIPEWIRE_SHARED=ON -DSDL_PULSEAUDIO=ON -DSDL_PULSEAUDIO_SHARED=ON -DSDL_ALSA=ON -DSDL_ALSA_SHARED=ON \
    -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_RENDER=OFF -DSDL_GPU=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_CAMERA=OFF -DSDL_DIALOG=OFF -DSDL_TRAY=OFF \
    -DSDL_JOYSTICK=ON -DSDL_HIDAPI=ON -DSDL_VIRTUAL_JOYSTICK=ON -DSDL_LIBUDEV=ON -DSDL_DBUS=ON -DSDL_IBUS=OFF \
    -DSDL_LIBURING=OFF -DSDL_RPATH=OFF
"$CMAKEBASE/CMake/bin/cmake.exe" --build "$BUILDW"
"$CMAKEBASE/CMake/bin/cmake.exe" --install "$BUILDW"
cp "$BASE/src/LICENSE.txt" "$PREFIXW/SDL3-LICENSE.txt"
printf '{"name":"SDL3","version":"%s","source":"https://github.com/libsdl-org/SDL/releases/download/release-%s/SDL3-%s.tar.gz","linkage":"static","licence":"Zlib","variant":"full","target":"x86_64-linux-gnu"}\n' "$VERSION" "$VERSION" "$VERSION" > "$PREFIXW/fgo-pin.json"
echo "SDL3 $VERSION (Linux x86-64) installed: $PREFIXW"
