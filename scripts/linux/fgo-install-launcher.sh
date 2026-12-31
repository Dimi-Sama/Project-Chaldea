#!/bin/sh
# Adds (or removes) the FGO Arcade Portable launcher entry of THIS extracted package to the current user's application
# menu. It writes one file, ${XDG_DATA_HOME:-$HOME/.local/share}/applications/fgo-arcade-portable.desktop, and touches
# nothing else: no root, no package manager, no Steam configuration.
#
#   ./fgo-install-launcher.sh              # install / refresh the menu entry (also usable as a KDE desktop icon)
#   ./fgo-install-launcher.sh --remove     # delete that file
#   ./fgo-install-launcher.sh --print      # show the entry without writing it
#
# Steam Gaming Mode: in Desktop Mode choose "Add a Non-Steam Game", Browse..., select bin/fgo-launcher-rs of this package
# (the same path the entry uses). It is a native Linux program: do not set a compatibility tool. The launcher picks the
# game, the Master slot and the settings with the gamepad or touch screen; no terminal is needed.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
exe="$here/bin/fgo-launcher-rs"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
target="$data/applications/fgo-arcade-portable.desktop"
mode=install
case "${1:-}" in
    '') ;;
    --remove) mode=remove ;;
    --print) mode=print ;;
    -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
esac
if [ "$mode" = remove ]; then
    rm -f -- "$data/icons/hicolor/256x256/apps/project-chaldea.png"
    if [ -f "$target" ]; then rm -f -- "$target"; echo "removed $target"; else echo "no entry at $target"; fi
    exit 0
fi
[ -x "$exe" ] || { echo "this package has no launcher: $exe is missing (see README-LINUX.md)" >&2; exit 2; }
# Exec quoting of the Desktop Entry specification: double quotes, with \ " ` $ escaped by a backslash.
start="$here/bin/start-launcher.sh"   # checks the machine libraries, shows a window when one is missing, then runs the launcher
[ -x "$start" ] || start="$exe"
icon="$here/fgo-arcade.png"
work="$here/bin"
# An AppImage is mounted somewhere else at every start: the entry names the AppImage itself, and the icon is copied.
if [ -n "${APPIMAGE:-}" ]; then
    start="$APPIMAGE"; exe="$APPIMAGE"; work=$(dirname -- "$APPIMAGE")
    if [ "$mode" = install ] && [ -f "$icon" ]; then
        mkdir -p -- "$data/icons/hicolor/256x256/apps"
        cp -- "$icon" "$data/icons/hicolor/256x256/apps/project-chaldea.png"
    fi
    icon=project-chaldea
fi
[ -f "$icon" ] || [ "$icon" = project-chaldea ] || icon=applications-games
quoted=$(printf '%s' "$start" | sed 's/[\\"`$]/\\&/g')
case "$here" in *'
'*) echo "the package path contains a newline" >&2; exit 2 ;; esac
entry=$(cat <<EOF
[Desktop Entry]
Type=Application
Version=1.0
Name=Project Chaldea
Comment=Play FGO Arcade with your own game folder
Exec="$quoted"
Path=$work
Icon=$icon
Terminal=false
Categories=Game;
StartupWMClass=fgo-arcade-launcher
EOF
)
if [ "$mode" = print ]; then printf '%s\n' "$entry"; exit 0; fi
mkdir -p -- "$data/applications"
tmp=$(mktemp "$data/applications/.fgo-entry-XXXXXX")
printf '%s\n' "$entry" > "$tmp"
chmod 644 "$tmp"
mv -f -- "$tmp" "$target"
echo "installed $target"
echo "Steam Gaming Mode: add $exe as a Non-Steam Game (no compatibility tool)."
