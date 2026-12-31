#!/bin/sh
# Pinned SDL3 for the gamepad backend (src/runtime/gamepad_sdl3.c): fetch the official source release, check it against
# the pinned SHA-256, build a static library with the project's own compiler, install it below build/deps.
#
#   sh scripts/fetch-sdl3.sh            # download (if needed), verify, build, install
#   sh scripts/fetch-sdl3.sh verify     # only check an already downloaded archive against the pin
#   sh scripts/fetch-sdl3.sh full       # the same source with video (windows, Vulkan surfaces), audio and events as well:
#                                       # the portable host layer (window_sdl3.c, audio backend); prefix .../install-full
#
# What is fetched: one file, the source archive the SDL project publishes for the release tag, over HTTPS from the
# project's own release page. No prebuilt binary or DLL is downloaded; nothing is installed outside this worktree.
# The pin below is the SHA-256 GitHub's release API reports for that asset (read on 2026-10-13); a different archive
# is refused. SDL is under the zlib licence (LICENSE.txt in the archive, copied next to the installed library).
#
# Only the subsystems the backend needs are built: joystick, gamepad, HIDAPI (DualSense / DualShock / Switch Pro
# drivers), haptic and sensor (their dependencies), events. Video, audio, render, GPU, camera, dialogs are off.
# After it finishes, configure the project with the printed -DFGO_SDL3_ROOT=<prefix>.
set -e
VERSION=3.4.18
SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3
URL="https://github.com/libsdl-org/SDL/releases/download/release-$VERSION/SDL3-$VERSION.tar.gz"

ROOTU="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="${FGO_DEPS:-$ROOTU/build/deps}"
BASE="$DEPS/SDL3-$VERSION"
ARCHIVE="$DEPS/download/SDL3-$VERSION.tar.gz"
SDK='C:\Program Files (x86)\Windows Kits\10'
SDKV=$(ls '/c/Program Files (x86)/Windows Kits/10/Include' | grep '^10\.' | sort -V | tail -1)
TOOLS='C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC'
VC="$TOOLS\\$(ls "$(cygpath -u "$TOOLS")" | grep '^14\.' | sort -V | tail -1)"
CMAKEBASE='/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake'
LLVM='C:/Program Files/LLVM/bin'
SDKBIN="C:/Program Files (x86)/Windows Kits/10/bin/$SDKV/x64"

verify() {
    [ -f "$ARCHIVE" ] || { echo "no archive at $ARCHIVE"; return 1; }
    actual="$(sha256sum "$ARCHIVE" | cut -d' ' -f1)"
    if [ "$actual" != "$SHA256" ]; then
        echo "SHA-256 mismatch for SDL3-$VERSION.tar.gz"; echo "  pinned $SHA256"; echo "  actual $actual"; return 1
    fi
    echo "SDL3-$VERSION.tar.gz matches the pinned SHA-256 $SHA256"
}

mkdir -p "$DEPS/download"
if [ "$1" = verify ]; then verify; exit $?; fi
VARIANT=gamepad; [ "$1" = full ] && VARIANT=full
if [ ! -f "$ARCHIVE" ]; then
    echo "fetching $URL"
    curl -fL --proto '=https' --tlsv1.2 -m 600 -o "$ARCHIVE.part" "$URL"
    mv "$ARCHIVE.part" "$ARCHIVE"
fi
verify || { echo "refusing to build from an archive that does not match the pin (delete it to fetch again)"; exit 1; }

if [ ! -f "$BASE/src/CMakeLists.txt" ]; then
    rm -rf "$BASE/src.tmp"; mkdir -p "$BASE/src.tmp"
    tar -xzf "$ARCHIVE" -C "$BASE/src.tmp"
    mv "$BASE/src.tmp/SDL3-$VERSION" "$BASE/src"; rmdir "$BASE/src.tmp"
fi

export INCLUDE="$VC\\include;$SDK\\Include\\$SDKV\\ucrt;$SDK\\Include\\$SDKV\\shared;$SDK\\Include\\$SDKV\\um;$SDK\\Include\\$SDKV\\winrt"
export LIB="$VC\\lib\\x64;$SDK\\Lib\\$SDKV\\ucrt\\x64;$SDK\\Lib\\$SDKV\\um\\x64"
SUFFIX=""; [ "$VARIANT" = full ] && SUFFIX="-full"
SRCW="$(cygpath -m "$BASE/src")"; BUILDW="$(cygpath -m "$BASE/build$SUFFIX")"; PREFIXW="$(cygpath -m "$BASE/install$SUFFIX")"
if [ "$VARIANT" = full ]; then SUBSYSTEMS="-DSDL_VIDEO=ON -DSDL_VULKAN=ON -DSDL_AUDIO=ON -DSDL_RENDER=OFF -DSDL_GPU=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_CAMERA=OFF -DSDL_DIALOG=OFF -DSDL_TRAY=OFF"
else SUBSYSTEMS="-DSDL_VIDEO=OFF -DSDL_AUDIO=OFF -DSDL_RENDER=OFF -DSDL_GPU=OFF -DSDL_CAMERA=OFF -DSDL_DIALOG=OFF -DSDL_TRAY=OFF"; fi
"$CMAKEBASE/CMake/bin/cmake.exe" -S "$SRCW" -B "$BUILDW" -G Ninja \
    "-DCMAKE_MAKE_PROGRAM=$(cygpath -m "$CMAKEBASE/Ninja/ninja.exe")" \
    "-DCMAKE_C_COMPILER=$LLVM/clang-cl.exe" "-DCMAKE_CXX_COMPILER=$LLVM/clang-cl.exe" "-DCMAKE_LINKER=$LLVM/lld-link.exe" \
    "-DCMAKE_RC_COMPILER=$SDKBIN/rc.exe" "-DCMAKE_MT=$SDKBIN/mt.exe" \
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$PREFIXW" \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_DOCS=OFF \
    $SUBSYSTEMS \
    -DSDL_JOYSTICK=ON -DSDL_HIDAPI=ON -DSDL_VIRTUAL_JOYSTICK=ON
"$CMAKEBASE/CMake/bin/cmake.exe" --build "$BUILDW"
"$CMAKEBASE/CMake/bin/cmake.exe" --install "$BUILDW"
cp "$BASE/src/LICENSE.txt" "$BASE/install$SUFFIX/SDL3-LICENSE.txt"
printf '{"name":"SDL3","version":"%s","source":"%s","sha256":"%s","linkage":"static","licence":"Zlib","variant":"%s"}\n' "$VERSION" "$URL" "$SHA256" "$VARIANT" > "$BASE/install$SUFFIX/fgo-pin.json"
echo "SDL3 $VERSION installed: configure with -DFGO_SDL3_ROOT=$PREFIXW"
