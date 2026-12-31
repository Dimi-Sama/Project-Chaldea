#!/bin/sh
# Everything docs/BUILDING.md lists, into build/deps and build/recomp-tools-linux, for a Windows computer that has only Visual
# Studio, Git and Python: sh scripts/ci/deps.sh. GitHub's own builds use it. Each archive is checked against its SHA-256, and what
# is there already stays. LLVM goes to C:\Program Files\LLVM (scripts and cmake look there): only with FGO_CI=1.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd); D="$ROOT/build/deps"; mkdir -p "$D/download"; cd "$D"
gh=https://github.com
get() { # name in download/, SHA-256, address
  [ -f "download/$1" ] || { echo "fetching $1"; curl -fsSL --retry 3 --proto '=https' -o "download/$1.part" "$3"; mv "download/$1.part" "download/$1"; }
  echo "$2 *download/$1" | sha256sum -c --quiet || { echo "$1 is not the expected file"; exit 1; }
}
# files of one commit, without the rest of a large repository: folder, address, commit, paths... (Git Bash must not rewrite them)
part() {
  to=$1; url=$2; commit=$3; shift 3; [ ! -f "$to/.whole" ] || return 0
  rm -rf "$to"; git init -q "$to"; git -C "$to" config core.autocrlf false; MSYS_NO_PATHCONV=1 git -C "$to" sparse-checkout set --no-cone "$@"
  GIT_LFS_SKIP_SMUDGE=1 git -C "$to" fetch -q --depth 1 --filter=blob:none "$url" "$commit"
  GIT_LFS_SKIP_SMUDGE=1 git -C "$to" checkout -q FETCH_HEAD; rm -rf "$to/.git"; touch "$to/.whole"
}
if [ "${FGO_CI:-0}" = 1 ]; then
  llvm="/c/Program Files/LLVM"
  if ! "$llvm/bin/clang.exe" --version 2>/dev/null | grep -q "version 23\.1\.2 "; then
    get llvm.tar.zst ceaee048142fece144752c6f6431cb0905a7a6160f78ab8cf5cf0b6216f99418 $gh/llvm/llvm-project/releases/download/llvmorg-23.1.2/clang+llvm-23.1.2-x86_64-pc-windows-msvc.tar.zst
    rm -rf "$llvm"; mkdir -p "$llvm"; zstd -dc --long=31 download/llvm.tar.zst | tar -xf - -C "$llvm" --strip-components=1; rm download/llvm.tar.zst
  fi
  # the scripts look for the Build Tools; another edition has the same folders
  if [ ! -d "/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC" ]; then
    vs=$("/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe" -latest -version "[17,18)" -property installationPath | tr -d '\r')
    powershell -NoProfile -Command "New-Item -ItemType Junction -Force -Path 'C:\\Program Files (x86)\\Microsoft Visual Studio\\2022\\BuildTools' -Target '$vs'" > /dev/null
  fi
fi
if [ ! -f rust/cargo/bin/cargo.exe ]; then
  curl -fsSL --retry 3 -o download/rustup-init.exe https://static.rust-lang.org/rustup/dist/x86_64-pc-windows-msvc/rustup-init.exe
  RUSTUP_HOME="$(cygpath -m "$D/rust/rustup")" CARGO_HOME="$(cygpath -m "$D/rust/cargo")" download/rustup-init.exe -y -q --no-modify-path --profile minimal --default-toolchain 1.100.1 --target x86_64-unknown-linux-gnu
fi
H=Vulkan-Headers-b379292b2ab6df5771ba9870d53cf8b2c9295daf
get vulkan-headers-1.3.290.tar.gz 2ad177c0e468ac2eb3db9b5be6b8a18a6730d339378ac670e5fbda3503ac7d64 $gh/KhronosGroup/Vulkan-Headers/archive/${H#Vulkan-Headers-}.tar.gz
[ -d "headers-1.3.290/$H" ] || { mkdir -p headers-1.3.290; tar -xzf download/vulkan-headers-1.3.290.tar.gz -C headers-1.3.290; }
get vulkan-headers-1.4.354.tar.gz 4ca3606e57728febf8aef097c9d7ba6c52385955bb4a6dc06fcf9fc3d76541de $gh/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.354.tar.gz
[ -d vulkan-headers-1.4.354 ] || { mkdir vulkan-headers-1.4.354; tar -xzf download/vulkan-headers-1.4.354.tar.gz -C vulkan-headers-1.4.354; }
get glslang-windows.zip 82bf434e69b9bb4829de7e2b4bc2c5e7a7861e53d66cf75e5cc70f5f694a8d9b $gh/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-windows-x86_64-release.zip
[ -d glslang-16.6.0 ] || python -m zipfile -e download/glslang-windows.zip glslang-16.6.0
get fsr2.zip b1f7f5c138a230caa5d40609fa739b239800794604b62a1a667c1e45f2f1e9ad $gh/GPUOpen-Effects/FidelityFX-FSR2/archive/refs/tags/v2.2.1.zip
F="$D/fidelityfx-fsr2"
[ -d "$F/FidelityFX-FSR2-2.2.1" ] || python -m zipfile -e download/fsr2.zip "$F"
[ -f "$F/generated/vk/ffx_fsr2_rcas_pass_permutations.h" ] || sh "$ROOT/scripts/render/fsr2_build_shaders.sh" "$F/FidelityFX-FSR2-2.2.1" "$F/generated/vk" | grep shader
part fidelityfx-sdk-2.4.0 $gh/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK 7539ae8b6568ad29ed78a753404351daf3b5cca7 /Kits/FidelityFX/api/include/ /Kits/FidelityFX/upscalers/include/
part nvidia-dlss-310.9.16 $gh/NVIDIA/DLSS 9981c6350dc58c0ce21f024fd65e31e851c31689 /LICENSE.txt /include/ /lib/Windows_x86_64/x64/ /lib/Linux_x86_64/libnvsdk_ngx.a
[ -f fidelityfx-fsr1/fgo-pin.json ] || sh "$ROOT/scripts/fetch-fsr1.sh"
[ -f SDL3-3.4.18/install-full/fgo-pin.json ] || sh "$ROOT/scripts/fetch-sdl3.sh" full
[ -f linux-sysroot-bullseye-amd64/fgo-pin.json ] || sh "$ROOT/scripts/linux/fetch-sysroot.sh"
[ -f SDL3-3.4.18/install-linux/fgo-pin.json ] || sh "$ROOT/scripts/linux/build-sdl3.sh"
[ -f glslang-16.6.0-linux-src/install/fgo-pin.json ] || sh "$ROOT/scripts/linux/build-glslang.sh"
# clang, mold and compiler-rt for the player's Linux PC, as in the version 0.1.1 that was tried on a Steam Deck
T="$ROOT/build/recomp-tools-linux"
if [ ! -f "$T/mold-LICENSE.txt" ]; then
  n=Project-Chaldea-v0.1.1-Linux-x86_64.tar.gz; rm -rf tools; mkdir -p "$T" tools
  get $n 0633dd7687e9770e25c168fafe170ee5f34387c342589c07ccd41287b26f5486 $gh/Dimi-Sama/Project-Chaldea/releases/download/v0.1.1/$n
  tar -xzf download/$n -C tools --strip-components=1 --wildcards '*/share/recomp/*' '*/share/licenses/mold.txt'
  mv tools/share/recomp/* "$T/"; mv tools/share/licenses/mold.txt "$T/mold-LICENSE.txt"; rm -rf tools download/$n
fi
# without these the build goes on and leaves a part out
for f in fidelityfx-sdk-2.4.0/Kits/FidelityFX/api/include/ffx_api.h fidelityfx-sdk-2.4.0/Kits/FidelityFX/upscalers/include/ffx_upscale.h \
         nvidia-dlss-310.9.16/include/nvsdk_ngx_vk.h nvidia-dlss-310.9.16/LICENSE.txt nvidia-dlss-310.9.16/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib \
         nvidia-dlss-310.9.16/lib/Linux_x86_64/libnvsdk_ngx.a fidelityfx-fsr2/generated/vk/ffx_fsr2_accumulate_pass_permutations.h fidelityfx-fsr1/ffx_fsr1.h; do
  [ -s "$f" ] || { echo "missing: $f"; exit 1; }
done
echo "everything is there"
