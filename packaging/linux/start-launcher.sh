#!/bin/sh
# Starts the launcher of Project Chaldea. This is what the desktop entry runs; nothing here is needed to play by hand.
# It finds the package from its own location (never from the working directory), checks that the launcher's machine libraries
# are present, and reports a missing piece in a window (kdialog, zenity or xmessage) instead of failing silently.
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P) || exit 1
exe="$here/bin/fgo-launcher-rs"
say() {   # title, message
    if command -v kdialog >/dev/null 2>&1; then kdialog --title "$1" --error "$2" 2>/dev/null
    elif command -v zenity >/dev/null 2>&1; then zenity --error --title "$1" --text "$2" 2>/dev/null
    elif command -v xmessage >/dev/null 2>&1; then xmessage -center "$1: $2" 2>/dev/null
    else printf '%s: %s\n' "$1" "$2" >&2; fi
}
[ -x "$exe" ] || { say "Project Chaldea" "The launcher program is missing from this package ($exe). Extract the whole archive again."; exit 1; }
missing=$(ldd "$exe" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found.*/\1/p' | sort -u | tr '\n' ' ')
if [ -n "$missing" ]; then
    say "Project Chaldea: a system library is missing" "The launcher needs these libraries from your system: $missing
On CachyOS / Arch install the packages that provide them (for example systemd-libs for libudev), then start the launcher again. Nothing was changed."
    exit 1
fi
# NVIDIA's Vulkan driver is the system's own; it is never installed or replaced from here.
if ! ldconfig -p 2>/dev/null | grep -q 'libvulkan\.so\.1'; then
    say "Project Chaldea: Vulkan is missing" "The Vulkan loader (libvulkan.so.1) was not found. Install your distribution's Vulkan loader and your GPU's Vulkan driver, then start the launcher again."
    exit 1
fi
# A menu entry with this package's real paths and icon, in the user's own application menu (one file, removable with
# fgo-install-launcher.sh --remove); a failure here never stops the launcher.
[ -x "$here/fgo-install-launcher.sh" ] && "$here/fgo-install-launcher.sh" >/dev/null 2>&1 || true
exec "$exe" "$@"
