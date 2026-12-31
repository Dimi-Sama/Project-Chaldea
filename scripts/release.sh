#!/bin/sh
# All files of one version, stable or beta, from the committed state: sh scripts/release.sh <0.1.2 | 0.1.2-beta.1 | dev>
# Writes build/release-v<version>/ and publishes nothing. "dev" is a build that never updates itself. The program itself is built first, unless
# FGO_SAME_PROGRAM=1 says that only the launcher and the packages changed. FGO_UPDATE_SERVER: see core/update.rs, for tests.
# FGO_APPIMAGE=0: without the AppImage. The PS5 kit is added when FGO_PS5_KIT and FGO_PS5_LICENSES say where its parts are.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd); cd "$ROOT"; version=$1
[ ! -f scripts/qa/local.sh ] || . scripts/qa/local.sh # where things are on this PC
echo "$version" | grep -Eqx '[0-9]+\.[0-9]+\.[0-9]+(-beta\.[1-9][0-9]*)?|dev' || { echo "not a version: $version"; exit 2; }
[ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "commit first"; exit 2; }
[ "$version" = dev ] || grep -q "^## ${version%-beta.*} " CHANGELOG.md || { echo "CHANGELOG.md has no ## ${version%-beta.*}"; exit 2; }
R=build/release-v$version${FGO_UPDATE_SERVER:+-test}; [ ! -e "$R" ] || { echo "$R exists"; exit 2; }
if [ "${FGO_SAME_PROGRAM:-0}" != 1 ]; then
  FGO_RELEASE=1 cmd //c "scripts\\qa\\build-player.cmd" -j 8; PLAYER=1 sh scripts/qa/build-linux.sh
fi
export CHALDEA_VERSION="${version#dev}" CHALDEA_UPDATE_SERVER="${FGO_UPDATE_SERVER:-}"
sh scripts/build-launcher-rs.sh windows; sh scripts/build-launcher-rs.sh linux
[ "$version" = dev ] || grep -qa "$version" build/launcher-rs/release/fgo-launcher-rs.exe || { echo "the launcher does not know its version"; exit 1; }
mkdir -p "$R"; n="Project-Chaldea-v$version"
# the packages do not depend on each other
sh scripts/package-windows-rs.sh "$ROOT/$R/win" > "$R/windows.log" 2>&1 & a=$!
FGO_LINUX_PACKAGE_DIR="$ROOT/$R/linux" sh scripts/linux/package.sh > "$R/linux.log" 2>&1 & b=$!
c=
if [ -n "${FGO_PS5_KIT:-}" ]; then
  FGO_PS5_LICENSES="$FGO_PS5_LICENSES" sh scripts/package-ps5.sh "$FGO_PS5_KIT" "$ROOT/$R/ps5" > "$R/ps5.log" 2>&1 & c=$!
fi
for p in "$a windows" "$b linux" ${c:+"$c ps5"}; do wait "${p% *}" || { tail -n 5 "$R/${p#* }.log"; exit 1; }; done
mv "$R"/linux/*.tar.gz "$R/$n-Linux-x86_64.tar.gz"; rm -r "$R/linux"
[ "${FGO_APPIMAGE:-1}" = 0 ] || sh scripts/linux/appimage.sh "$R/$n-Linux-x86_64.tar.gz" "$R/$n-Linux-x86_64.AppImage"
python - "$R" "$n" <<'PY'
import hashlib, os, sys, zipfile
from pathlib import Path
r, n = Path(sys.argv[1]), sys.argv[2]
for folder, name, top in (("win", "Windows-x64", "Project Chaldea/"), ("ps5", "PS5-kit", "")):
    if not (r / folder).is_dir(): continue
    with zipfile.ZipFile(r / f"{n}-{name}.zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in sorted((r / folder).rglob("*")):
            if p.is_file(): z.write(p, top + p.relative_to(r / folder).as_posix())
sums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in sorted(r.glob(n + "-*")))
(r / "SHA256SUMS.txt").write_text(sums, newline="\n"); print(sums)
PY
rm "$R"/*.log
