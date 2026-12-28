#!/bin/sh
# Pinned Linux x86-64 sysroot for cross-compiling FGO Arcade Portable with the installed LLVM (clang, lld) on Windows.
#
#   sh scripts/linux/fetch-sysroot.sh          # download (if needed), verify, extract into build/deps
#   sh scripts/linux/fetch-sysroot.sh verify   # only check an already downloaded archive against the pin
#
# What is fetched: the Debian 11 "bullseye" amd64 sysroot that the Chromium project builds from Debian packages and
# publishes for its own Linux builds. The pin is the SHA-256 listed for "bullseye_amd64" in Chromium's
# build/linux/sysroot_scripts/sysroots.json (read on 2026-10-16); the archive is addressed by that hash, and a different
# archive is refused. Contents: glibc 2.31 (libc6 2.31-13+deb11u5), libstdc++ / libgcc of GCC 10, and the development
# headers of X11, Wayland (+ wayland-protocols), xkbcommon, PulseAudio, PipeWire 0.3, ALSA, udev, D-Bus, DRM, Vulkan.
# Every package's Debian control record (name, version, source) is kept in <sysroot>/debian/<package>/DEBIAN/control.
# All of them are Debian "main" (free software). The sysroot is only linked against: no file of it is redistributed
# with the build (the program loads the target machine's own glibc, libstdc++ and libraries at run time).
#
# Why glibc 2.31: a program linked against an older glibc runs on every newer one (symbol versioning), so the
# result runs on current distributions (Fedora 4x / Bazzite ship glibc 2.40+), not the other way round.
#
# Nothing is installed or configured outside build/deps of this worktree. Symbolic links of the archive are resolved
# to file copies (Windows without developer mode cannot create them); the linker only needs the files.
set -e
SHA256=aa2b968052fa851240b70e941de1b680459b8b19ab10763077ad13e625f81d22
URL="https://commondatastorage.googleapis.com/chrome-linux-sysroot/$SHA256"
MANIFEST="https://chromium.googlesource.com/chromium/src/+/main/build/linux/sysroot_scripts/sysroots.json"

ROOTU="$(cd "$(dirname "$0")/../.." && pwd)"
DEPS="$ROOTU/build/deps"
ARCHIVE="$DEPS/download/debian_bullseye_amd64_sysroot.tar.xz"
SYSROOT="$DEPS/linux-sysroot-bullseye-amd64"

verify() {
    [ -f "$ARCHIVE" ] || { echo "no archive at $ARCHIVE"; return 1; }
    actual="$(sha256sum "$ARCHIVE" | cut -d' ' -f1)"
    if [ "$actual" != "$SHA256" ]; then
        echo "SHA-256 mismatch for the bullseye amd64 sysroot"; echo "  pinned $SHA256"; echo "  actual $actual"; return 1
    fi
    echo "sysroot archive matches the pinned SHA-256 $SHA256"
}

mkdir -p "$DEPS/download"
if [ "$1" = verify ]; then verify; exit $?; fi
if [ ! -f "$ARCHIVE" ]; then
    echo "fetching $URL"
    curl -fL --proto '=https' --tlsv1.2 -m 600 -o "$ARCHIVE.part" "$URL"
    mv "$ARCHIVE.part" "$ARCHIVE"
fi
verify || { echo "refusing to use an archive that does not match the pin (delete it to fetch again)"; exit 1; }

if [ ! -f "$SYSROOT/fgo-pin.json" ]; then
    rm -rf "$SYSROOT"; mkdir -p "$SYSROOT"
    # links are recreated below as copies; tar reports the ones it cannot make, which is expected here
    tar -xJf "$ARCHIVE" -C "$SYSROOT" 2>/dev/null || true
    python - "$ARCHIVE" "$SYSROOT" <<'EOF'
import os, posixpath, shutil, sys, tarfile
archive, root = sys.argv[1], sys.argv[2]
links = [m for m in tarfile.open(archive).getmembers() if m.issym() or m.islnk()]
pending = links
while pending:
    left = []
    for m in pending:
        dst = os.path.join(root, m.name)
        if os.path.exists(dst) and not os.path.islink(dst):
            continue
        if m.issym():
            src = '.' + m.linkname if m.linkname.startswith('/') else posixpath.normpath(posixpath.join(posixpath.dirname(m.name), m.linkname))
        else:
            src = m.linkname
        srcp = os.path.join(root, src)
        if os.path.isdir(srcp):
            shutil.copytree(srcp, dst, dirs_exist_ok=True)
        elif os.path.isfile(srcp):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(srcp, dst)
        else:
            left.append(m)
    if len(left) == len(pending):
        sys.exit('unresolved links: ' + ', '.join(m.name for m in left[:20]))
    pending = left
print('%d links resolved as copies' % len(links))
EOF
    printf '{"name":"debian_bullseye_amd64_sysroot","source":"%s","manifest":"%s","sha256":"%s","glibc":"2.31","gcc":"10","licence":"Debian main packages; see debian/*/DEBIAN/control"}\n' "$URL" "$MANIFEST" "$SHA256" > "$SYSROOT/fgo-pin.json"
fi
echo "Linux sysroot ready: $SYSROOT"
echo "configure with -DCMAKE_TOOLCHAIN_FILE=cmake/linux-x86_64-clang.cmake (see docs/LINUX.md)"
