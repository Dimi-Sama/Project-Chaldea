#!/bin/sh
# The program for a PlayStation 5, up to its archives: sh scripts/ps5/build.sh [ninja options]. Then scripts/ps5/kit.sh.
set -e
cd "$(dirname "$0")/../.."; R=$(cygpath -m "$PWD"); [ ! -f scripts/qa/local.sh ] || . scripts/qa/local.sh; FGO_DEPS="${FGO_DEPS:-$R/build/deps}"
VS="C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake"
"$VS/CMake/bin/cmake.exe" -S "$R" -B "$R/build/ps5" -G Ninja "-DCMAKE_MAKE_PROGRAM=$VS/Ninja/ninja.exe" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF "-DFGO_PS5_COMMIT=$(git rev-parse --short HEAD)" \
  "-DCMAKE_TOOLCHAIN_FILE=$R/cmake/ps5-prospero.cmake" "-DFGO_GLSLANG_ROOT=$R/build/ps5kit/glslang" "-DFGO_VULKAN_HEADERS=$FGO_DEPS/headers-1.3.290/Vulkan-Headers-b379292b2ab6df5771ba9870d53cf8b2c9295daf/include" \
  "-DFGO_FSR2_ROOT=$FGO_DEPS/fidelityfx-fsr2" "-DFGO_FSR1_ROOT=$FGO_DEPS/fidelityfx-fsr1" "-DFGO_FFX_ROOT=$FGO_DEPS/fidelityfx-sdk-2.4.0"
"$VS/Ninja/ninja.exe" -C build/ps5 "$@"
