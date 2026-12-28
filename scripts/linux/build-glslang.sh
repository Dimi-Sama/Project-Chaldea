#!/bin/sh
# glslang for the Linux x86-64 build, from source: the commit of the glslang 16.6.0 release tag (the same release as the
# Windows libraries in build/deps/glslang-16.6.0), built with the installed LLVM against the pinned sysroot
# (scripts/linux/fetch-sysroot.sh). Installs to build/deps/glslang-16.6.0-linux-src/install.
#
#   sh scripts/linux/build-glslang.sh
#
# Why from source: Khronos's prebuilt Linux archive is compiled against a newer libstdc++ (GCC 11+) than the sysroot's
# GCC 10 one, so it does not link there; building the same commit here does. SPIRV-Tools is left out (ENABLE_OPT=OFF):
# the renderer uses it only for its optional development-time validator (vk_glsl.h glsl_validation), never at run time.
# Licence: glslang's LICENSE.txt (BSD-3-Clause / BSD-2-Clause / MIT / Apache-2.0 parts), copied next to the install.
#
# What is fetched: GitHub's source archive of commit e1b562a8 (tag 16.6.0, read from the GitHub API on 2026-10-16). The
# SHA-256 below is the one of that archive as downloaded on 2026-10-16; a different archive is refused.
set -e
COMMIT=e1b562a8bed273a02f30b59b66a5d499793cede5
SHA256=907174a24713c6202c146f164bf81783f1fbc79c8cb821a30f18f159eb980312
URL="https://github.com/KhronosGroup/glslang/archive/$COMMIT.tar.gz"
ROOTU="$(cd "$(dirname "$0")/../.." && pwd)"
DEPS="$ROOTU/build/deps"
ARCHIVE="$DEPS/download/glslang-16.6.0-src.tar.gz"
BASE="$DEPS/glslang-16.6.0-linux-src"
CMAKEBASE='/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake'
mkdir -p "$DEPS/download"
if [ ! -f "$ARCHIVE" ]; then
    echo "fetching $URL"
    curl -fL --proto '=https' --tlsv1.2 -m 600 -o "$ARCHIVE.part" "$URL"
    mv "$ARCHIVE.part" "$ARCHIVE"
fi
actual="$(sha256sum "$ARCHIVE" | cut -d' ' -f1)"
[ "$actual" = "$SHA256" ] || { echo "SHA-256 mismatch for $ARCHIVE (pinned $SHA256, actual $actual)"; exit 1; }
if [ ! -f "$BASE/src/CMakeLists.txt" ]; then
    rm -rf "$BASE/src.tmp"; mkdir -p "$BASE/src.tmp"
    tar -xzf "$ARCHIVE" -C "$BASE/src.tmp"
    mv "$BASE/src.tmp/glslang-$COMMIT" "$BASE/src"; rmdir "$BASE/src.tmp"
fi
SRCW="$(cygpath -m "$BASE/src")"; BUILDW="$(cygpath -m "$BASE/build")"; PREFIXW="$(cygpath -m "$BASE/install")"
"$CMAKEBASE/CMake/bin/cmake.exe" -S "$SRCW" -B "$BUILDW" -G Ninja \
    "-DCMAKE_MAKE_PROGRAM=$(cygpath -m "$CMAKEBASE/Ninja/ninja.exe")" \
    "-DCMAKE_TOOLCHAIN_FILE=$(cygpath -m "$ROOTU/cmake/linux-x86_64-clang.cmake")" \
    "-DPython3_EXECUTABLE=$(cygpath -m "$(command -v python)")" \
    -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$PREFIXW" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=ON \
    -DENABLE_GLSLANG_BINARIES=OFF -DENABLE_SPVREMAPPER=OFF -DENABLE_HLSL=OFF -DBUILD_EXTERNAL=OFF
"$CMAKEBASE/CMake/bin/cmake.exe" --build "$BUILDW"
"$CMAKEBASE/CMake/bin/cmake.exe" --install "$BUILDW"
cp "$BASE/src/LICENSE.txt" "$BASE/install/glslang-LICENSE.txt"
printf '{"name":"glslang","version":"16.6.0","commit":"%s","source":"%s","sha256":"%s","linkage":"static","target":"x86_64-linux-gnu","spirv_tools":false}\n' "$COMMIT" "$URL" "$SHA256" > "$BASE/install/fgo-pin.json"
echo "glslang 16.6.0 (Linux x86-64) installed: $PREFIXW"
