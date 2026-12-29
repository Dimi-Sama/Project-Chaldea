#!/bin/sh
# Windows PLAY folder with the Rust launcher: sh scripts/package-windows-rs.sh <new output dir>
# Contains no game code, game files, saves or settings: the launcher recompiles the player's own game on their PC with the
# compiler in share/recomp (docs/RECOMPILE.md). Built before: FGO_RELEASE=1 scripts/qa/build-player.cmd and
# scripts/build-launcher-rs.sh windows.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
out=$1; B=${FGO_WINDOWS_BUILD_DIR:-$ROOT/build/release-windows}; LLVM=${FGO_LLVM:-/c/Program Files/LLVM}
[ ! -e "$out" ] || { echo "$out exists; choose a new directory"; exit 2; }
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS="${FGO_DEPS:-$ROOT/build/deps}"
L="$ROOT/build/launcher-rs/release"; DLSS="$DEPS/nvidia-dlss-310.9.16"; FSR1="$DEPS/fidelityfx-fsr1"
builtins=$(ls "$LLVM"/lib/clang/*/lib/windows/clang_rt.builtins-x86_64.lib | head -1)
unrar=$(ls "$DEPS"/rust/cargo/registry/src/*/unrar_sys-*/vendor/unrar/license.txt | head -1)
licenses=$(ls -d "$DEPS"/rust/rustup/toolchains/*/share/doc/rust/licenses | head -1)
sdl="$DEPS/SDL3-3.4.18/install-full/SDL3-LICENSE.txt"
glslang="${FGO_GLSLANG_LICENSE:-$DEPS/glslang-16.6.0-linux-src/src/LICENSE.txt}"
fsr2=$(find "$DEPS/fidelityfx-fsr2" -maxdepth 3 -iname 'LICENSE.txt' | head -1)
# The Visual C++ runtime: a new Windows does not have it. These files may be given out beside a program.
crt=$(ls -d "${FGO_VS:-/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools}"/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT | sort -V | tail -1)
unifont="$ROOT/src/runtime/overlay/LICENSE-UNIFONT-OFL.txt"
for f in "$B/runtime-diagnostic-boot.exe" "$L/fgo-profiles.exe" "$L/fgo-launcher-rs.exe" "$LLVM/bin/clang.exe" "$LLVM/bin/lld-link.exe" \
         "$builtins" "$unrar" "$licenses/LLVM-exception.txt" "$licenses/Apache-2.0.txt" "$B/chaldea_dlss.dll" \
         "$DLSS/LICENSE.txt" "$FSR1/ffx_fsr1.h" "$FSR1/ffx_a.h" "$FSR1/license.txt" "$sdl" "$glslang" "$fsr2" "$unifont" \
         "$crt/msvcp140.dll" "$crt/vcruntime140.dll" "$crt/vcruntime140_1.dll"; do
  [ -f "$f" ] || { echo "missing: $f"; exit 2; }
done
# The runtime with the game linked in (build/recovery-windows) is over 100 MB; it must never be packaged.
[ "$(stat -c %s "$B/runtime-diagnostic-boot.exe")" -lt 40000000 ] || { echo "this runtime contains the translated game"; exit 2; }
mkdir -p "$out/bin" "$out/data" "$out/share/recomp" "$out/share/fsr1" "$out/licenses"
cp "$B/runtime-diagnostic-boot.exe" "$L/fgo-launcher-rs.exe" "$L/fgo-profiles.exe" "$out/bin/"
cp "$crt/msvcp140.dll" "$crt/vcruntime140.dll" "$crt/vcruntime140_1.dll" "$out/bin/"
# The DLSS module: the one file with NVIDIA code (modules/dlss). NVIDIA's own runtime and AMD's FSR 4.1 / 3.1 are not here:
# the launcher downloads them from NVIDIA and AMD (apps/launcher-rs/src/core/upscalers.rs).
cp "$B/chaldea_dlss.dll" "$out/bin/"; cp "$ROOT/modules/dlss/LICENSE" "$out/licenses/DLSS-module.txt"
cp "$ROOT/experiments/runtime-boot/data/runtime.cfg" "$ROOT/experiments/runtime-boot/data/manifest.txt" "$out/data/"
cp "$FSR1/ffx_a.h" "$FSR1/ffx_fsr1.h" "$FSR1/license.txt" "$out/share/fsr1/"
cp "$LLVM/bin/clang.exe" "$LLVM/bin/lld-link.exe" "$builtins" "$out/share/recomp/"
{ echo "clang, lld and compiler-rt (share/recomp) are part of the LLVM Project, https://llvm.org,"
  echo "under the Apache License 2.0 with LLVM exceptions:"; echo; cat "$licenses/LLVM-exception.txt"; echo; cat "$licenses/Apache-2.0.txt"; } > "$out/licenses/LLVM.txt"
cp "$ROOT/LICENSE" "$ROOT/THIRD-PARTY.md" "$out/licenses/"
cp "$unrar" "$out/licenses/unrar.txt"
cp "$ROOT/apps/recomp-rs/sleigh/LICENSE-ghidra.txt" "$out/licenses/Ghidra-SLEIGH.txt"
cp "$sdl" "$out/licenses/SDL3.txt"; cp "$glslang" "$out/licenses/glslang.txt"; cp "$fsr2" "$out/licenses/AMD-FSR2.txt"
cp "$DLSS/LICENSE.txt" "$out/licenses/NVIDIA-DLSS.txt"; cp "$unifont" "$out/licenses/Unifont.txt"
python "$ROOT/scripts/package_check.py" licenses "$DEPS/rust/cargo/registry/src" "$out/licenses/Rust-crates.txt" \
  "$ROOT/apps/launcher-rs/Cargo.lock" "$ROOT/src/runtime-rs/Cargo.lock"
cp "$ROOT/packaging/recomplauncher/recomplauncher.json" "$out/"
sed 's/\r$//; s/$/\r/' "$ROOT/packaging/windows/README-FIRST.txt" > "$out/README-FIRST.txt"
printf '@start "" "%%~dp0bin\\fgo-launcher-rs.exe"\r\n' > "$out/Project Chaldea.bat"
dirty=$(git -C "$ROOT" status --porcelain --untracked-files=no | head -n 1)
(cd "$out" && { echo "commit $(git -C "$ROOT" rev-parse HEAD)${dirty:+ (modified)}"; find bin data share -type f | LC_ALL=C sort | while IFS= read -r f; do sha256sum "$f"; done; } > manifest.txt)
if grep -qa "NVSDK_NGX_VULKAN" "$out/bin/runtime-diagnostic-boot.exe"; then echo "NVIDIA code in the game's program"; exit 1; fi
if find "$out" -iname 'nvngx*' -o -iname 'amd_fidelityfx*' | grep -q .; then echo "a file of NVIDIA or AMD in the package"; exit 1; fi
if find "$out" -iname 'fgo-game*' -o -iname 'ago.exe' -o -iname '*.farc' | grep -q .; then echo "game content in the package"; exit 1; fi
# every library a program asks for is in the package or part of Windows 10
for f in "$out"/bin/*.exe "$out"/bin/*.dll "$out"/share/recomp/*.exe; do
  "$LLVM/bin/llvm-readobj.exe" --coff-imports "$(cygpath -m "$f")" | tr -d '\r' | sed -n 's/^  Name: //p' | while IFS= read -r d; do
    case $(echo "$d" | tr A-Z a-z) in
      api-ms-win-*|advapi32.dll|bcrypt.dll|bcryptprimitives.dll|combase.dll|dbghelp.dll|dwmapi.dll|gdi32.dll|imm32.dll|kernel32.dll|ntdll.dll|ole32.dll|oleaut32.dll|opengl32.dll|setupapi.dll|shell32.dll|user32.dll|uxtheme.dll|version.dll|winmm.dll|ws2_32.dll) ;;
      *) [ -f "$(dirname "$f")/$(echo "$d" | tr A-Z a-z)" ] || { echo "refused: $f needs $d"; exit 1; } ;;
    esac
  done
done
python "$ROOT/scripts/package_check.py" paths "$out"
echo "package: $out"
