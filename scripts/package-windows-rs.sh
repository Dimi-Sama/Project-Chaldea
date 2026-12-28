#!/bin/sh
# Windows PLAY folder with the Rust launcher: sh scripts/package-windows-rs.sh <new output dir>
# Contains no game code, game files, saves or settings: the launcher recompiles the player's own game on their PC with the
# compiler in share/recomp (docs/RECOMPILE.md). Built before: scripts/qa/build-player.cmd, scripts/build-launcher-rs.sh windows.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
out=$1; B="$ROOT/build/player-windows"; LLVM=${FGO_LLVM:-/c/Program Files/LLVM}
[ ! -e "$out" ] || { echo "$out exists; choose a new directory"; exit 2; }
template=${FGO_TEMPLATE:-$ROOT/build/qa/native}   # data/, share/ and the shader compiler DLLs
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS="${FGO_DEPS:-$ROOT/build/deps}"
builtins=$(ls "$LLVM"/lib/clang/*/lib/windows/clang_rt.builtins-x86_64.lib | head -1)
unrar=$(ls "$DEPS"/rust/cargo/registry/src/*/unrar_sys-*/vendor/unrar/license.txt | head -1)
licenses=$(ls -d "$DEPS"/rust/rustup/toolchains/*/share/doc/rust/licenses | head -1)
for f in "$B/runtime-diagnostic-boot.exe" "$ROOT/build/launcher-rs/release/fgo-profiles.exe" "$ROOT/build/launcher-rs/release/fgo-launcher-rs.exe" "$template/bin/dxcompiler.dll" \
         "$LLVM/bin/clang.exe" "$LLVM/bin/lld-link.exe" "$builtins" "$unrar" "$licenses/LLVM-exception.txt" "$licenses/Apache-2.0.txt"; do
  [ -f "$f" ] || { echo "missing: $f"; exit 2; }
done
# The runtime with the game linked in (build/recovery-windows) is over 100 MB; it must never be packaged.
[ "$(stat -c %s "$B/runtime-diagnostic-boot.exe")" -lt 40000000 ] || { echo "this runtime contains the translated game"; exit 2; }
mkdir -p "$out/bin" "$out/share/recomp" "$out/licenses"
cp "$B/runtime-diagnostic-boot.exe" "$template/bin/dxcompiler.dll" "$template/bin/dxil.dll" "$out/bin/"
cp "$ROOT/build/launcher-rs/release/fgo-launcher-rs.exe" "$ROOT/build/launcher-rs/release/fgo-profiles.exe" "$out/bin/"
cp -r "$template/data" "$template/share" "$out/"
mkdir -p "$out/share/recomp"
cp "$LLVM/bin/clang.exe" "$LLVM/bin/lld-link.exe" "$builtins" "$out/share/recomp/"
{ echo "clang, lld and compiler-rt (share/recomp) are part of the LLVM Project, https://llvm.org,"
  echo "under the Apache License 2.0 with LLVM exceptions:"; echo; cat "$licenses/LLVM-exception.txt"; echo; cat "$licenses/Apache-2.0.txt"; } > "$out/licenses/LLVM.txt"
cp "$ROOT/LICENSE" "$ROOT/THIRD-PARTY.md" "$out/licenses/"
cp "$unrar" "$out/licenses/unrar.txt"
cp "$ROOT/apps/recomp-rs/sleigh/LICENSE-ghidra.txt" "$out/licenses/Ghidra-SLEIGH.txt"
cp "$ROOT/packaging/recomplauncher/recomplauncher.json" "$out/"
printf '@start "" "%%~dp0bin\\fgo-launcher-rs.exe"\r\n' > "$out/Project Chaldea.bat"
(cd "$out" && { echo "commit $(git -C "$ROOT" rev-parse HEAD)"; sha256sum bin/*.exe bin/*.dll share/recomp/*; } > manifest.txt)
if find "$out" -iname 'fgo-game*' -o -iname 'ago.exe' -o -iname '*.farc' | grep -q .; then echo "game content in the package"; exit 1; fi
echo "package: $out"
