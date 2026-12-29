#!/bin/sh
# Cross-build the Linux x86-64 runtime into build/linux (configured once with the pinned dependencies), then build the given targets (default: all).
#   sh scripts/qa/build-linux.sh [ninja targets...]
#   PLAYER=1 sh scripts/qa/build-linux.sh ...      -> build/player-linux, the program for players (no translated game inside)
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W() { cygpath -m "$1"; }
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS="${FGO_DEPS:-$(W "$ROOT")/build/deps}"
VS="C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake"
CMAKE="$VS/CMake/bin/cmake.exe"; NINJA="$VS/Ninja/ninja.exe"
B="$ROOT/build/linux"; MODULE=OFF
[ "${PLAYER:-0}" != 1 ] || { B="$ROOT/build/player-linux"; MODULE=ON; }
if [ ! -f "$B/CMakeCache.txt" ]; then
  "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_MAKE_PROGRAM=$NINJA" \
    "-DCMAKE_TOOLCHAIN_FILE=$(W "$ROOT/cmake/linux-x86_64-clang.cmake")" \
    "-DFGO_LINUX_SYSROOT=$DEPS/linux-sysroot-bullseye-amd64" \
    "-DFGO_SDL3_ROOT=$DEPS/SDL3-3.4.18/install-linux" "-DSDL3_DIR=$DEPS/SDL3-3.4.18/install-linux/lib/cmake/SDL3" \
    "-DFGO_GLSLANG_ROOT=$DEPS/glslang-16.6.0-linux-src/install" \
    "-DFGO_VULKAN_HEADERS=$DEPS/headers-1.3.290/Vulkan-Headers-b379292b2ab6df5771ba9870d53cf8b2c9295daf/include" \
    "-DFGO_FSR1_ROOT=$DEPS/fidelityfx-fsr1" "-DFGO_FSR2_ROOT=$DEPS/fidelityfx-fsr2" "-DFGO_DLSS_ROOT=$DEPS/nvidia-dlss-310.9.16" \
    "-DFGO_BOOT_GENERATED_DIR=${FGO_BOOT_GENERATED_DIR:-}" \
    -DFGO_BOOT_POOL_OPT=-O2 -DFGO_LIFT_LOCAL_FLAGS=ON -DFGO_GAME_MODULE=$MODULE -DFGO_RELEASE=$MODULE
elif ! grep -q "^FGO_FSR2_ROOT:" "$B/CMakeCache.txt"; then
  # an older configuration: the temporal upscalers' SDKs (V0.3.1) added to it
  "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" "-DFGO_FSR2_ROOT=$DEPS/fidelityfx-fsr2" "-DFGO_DLSS_ROOT=$DEPS/nvidia-dlss-310.9.16"
fi
# the ported runtime modules in Rust (cmake/fgo-rust.cmake), added to an older configuration too
grep -q "^FGO_FFX_ROOT:PATH=C" "$B/CMakeCache.txt" || "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" "-DFGO_FFX_ROOT:PATH=$DEPS/fidelityfx-sdk-2.4.0"
grep -q "^FGO_FSR4_VULKAN_HEADERS:PATH=$DEPS" "$B/CMakeCache.txt" || "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" "-DFGO_FSR4_VULKAN_HEADERS:PATH=$DEPS/vulkan-headers-1.4.354/Vulkan-Headers-1.4.354/include"
grep -q "^FGO_CARGO:FILEPATH=C" "$B/CMakeCache.txt" || "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" \
  "-DFGO_CARGO=$DEPS/rust/cargo/bin/cargo.exe" "-DFGO_RUSTUP_HOME=$DEPS/rust/rustup" "-DFGO_CARGO_HOME=$DEPS/rust/cargo"
[ $MODULE = OFF ] || grep -q "^FGO_RELEASE:BOOL=ON" "$B/CMakeCache.txt" || "$CMAKE" -S "$(W "$ROOT")" -B "$(W "$B")" -DFGO_RELEASE=ON
"$NINJA" -C "$(W "$B")" "$@"
