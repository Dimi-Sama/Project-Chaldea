#!/bin/sh
# The Linux package as one AppImage: sh scripts/linux/appimage.sh <project-chaldea-linux-*.tar.gz> <out.AppImage>
# Needs python, curl and mksquashfs 4.5 or newer (FGO_MKSQUASHFS: the command, for example one that runs in WSL).
# AppRun, the desktop entry, the icon and recomplauncher.json are at the top, the package itself is in usr/.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P); package=$1; out=$2
[ -f "$package" ] || { echo "no package: $package" >&2; exit 2; }
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS=${FGO_DEPS:-$ROOT/build/deps}
# the start code of every AppImage (MIT), one fixed version
RUNTIME_URL=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
RUNTIME_SHA=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
runtime="$ROOT/build/appimage/runtime-x86_64"; work="$ROOT/build/appimage"
mkdir -p "$work"
[ -f "$runtime" ] || curl -fsSL --retry 3 -o "$runtime" "$RUNTIME_URL"
[ "$(sha256sum "$runtime" | cut -d' ' -f1)" = "$RUNTIME_SHA" ] || { echo "the AppImage runtime is not the expected one; delete $runtime" >&2; exit 1; }
python - "$package" "$ROOT/packaging/linux" "$work/image.tar" <<'PY'
import io, sys, tarfile
package, extra, out = sys.argv[1:]
entry = """[Desktop Entry]
Type=Application
Name=Project Chaldea
Comment=Play FGO Arcade with your own game folder
Exec=AppRun
Icon=project-chaldea
Terminal=false
Categories=Game;
"""
with tarfile.open(package) as a, tarfile.open(out, 'w', format=tarfile.GNU_FORMAT) as t:
    def add(name, data, mode=0o644):
        i = tarfile.TarInfo(name); i.size = len(data); i.mode = mode; i.mtime = when; i.uname = i.gname = 'root'
        t.addfile(i, io.BytesIO(data))
    members = a.getmembers(); top = members[0].name.split('/')[0]; when = int(members[0].mtime)
    read = lambda n: a.extractfile(top + '/' + n).read()
    add('AppRun', open(extra + '/AppRun', 'rb').read().replace(b'\r', b''), 0o755)
    add('project-chaldea.desktop', entry.encode())
    add('project-chaldea.png', read('fgo-arcade.png'))
    add('recomplauncher.json', read('recomplauncher.json'))
    for m in members:
        rest = m.name[len(top):].strip('/')
        if rest in ('recomplauncher.json', 'Project Chaldea.desktop', 'README-FIRST.txt', 'fgo-steamdeck.sh'): continue
        m.name = 'usr/' + rest if rest else 'usr'; m.pax_headers = {}
        t.addfile(m, a.extractfile(m) if m.isfile() else None)
PY
rm -f "$work/image.squashfs"
(cd "$work" && ${FGO_MKSQUASHFS:-mksquashfs} - image.squashfs -tar -comp zstd -Xcompression-level 19 -b 256K -all-root -no-progress -quiet < image.tar)
cat "$runtime" "$work/image.squashfs" > "$out"; chmod +x "$out"; rm -f "$work/image.tar" "$work/image.squashfs"
ls -l "$out"
