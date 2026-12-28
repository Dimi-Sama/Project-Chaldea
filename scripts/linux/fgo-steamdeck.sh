#!/bin/sh
# FGO Arcade Portable on the Steam Deck: the package's Qt launcher with everything it writes kept inside this package
# (isolated/: launcher settings, Master slots, sessions and logs, shader caches). Other installations and the
# Masters of ~/.local/state/fgo-arcade-portable are neither read nor written.
#
#   ./fgo-steamdeck.sh                        start the launcher with the settings saved last time
#   ./fgo-steamdeck.sh --preset NAME          save a Steam Deck preset, then start the launcher
#   ./fgo-steamdeck.sh --render-scale native|dynamic   change only the 3D render scale (saved)
#   ./fgo-steamdeck.sh --preset NAME --no-launch
#   ./fgo-steamdeck.sh --print                show the isolated directories and the current settings
#
# Output is always the game's own 1280x720 mode, shown pixel for pixel (40-pixel bars on the 1280x800 panel: the game
# has no 16:10 picture). No FSR, no sharpening. The 3D render scale is the original game's own dynamic resolution
# (between 2/3 and 1 of 1280x720, from its measured GPU time; on the Deck it holds 2/3) unless "native" is chosen.
# Presets (README-STEAM-DECK.md has the measured battle results):
#   quality      60 FPS target, native TAA on, dynamic 3D scale, default shadows, bloom / depth of field / motion blur on
#   balanced     60 FPS target, TAA off, dynamic 3D scale, default shadows, all effects on                (the default)
#   performance  as balanced with 1024 shadows (less GPU work; no measured FPS change on the Deck)
#   native3d     3D always at the full 1280x720, TAA off, all effects on: sharper, about 51 FPS in battle (not 60)
#   90hz         EXPERIMENTAL 90 FPS target (60 Hz simulation, camera-only interpolation), TAA off, 1024 shadows,
#                dynamic 3D scale, bloom / depth of field / motion blur off; not sustained in battle (README)
#
# Gaming Mode: add this script as a Non-Steam Game (no compatibility tool). Steam Input's default gamepad layout is used.
set -eu
PKG=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
ISO="$PKG/isolated"
preset=; scale=; launch=1; print=0
while [ "$#" -gt 0 ]; do
    case "$1" in
    --preset) [ "$#" -ge 2 ] || { echo '--preset needs a name' >&2; exit 2; }; preset=$2; shift 2 ;;
    --render-scale) [ "$#" -ge 2 ] || { echo '--render-scale needs native or dynamic' >&2; exit 2; }; scale=$2; shift 2 ;;
    --no-launch) launch=0; shift ;;
    --print) print=1; launch=0; shift ;;
    -h|--help) sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $1 (--help)" >&2; exit 2 ;;
    esac
done
case "$scale" in ''|native|dynamic) ;; *) echo "--render-scale: native or dynamic" >&2; exit 2 ;; esac
mkdir -p "$ISO/config/fgo-arcade-portable" "$ISO/state" "$ISO/cache"
export XDG_CONFIG_HOME="$ISO/config" XDG_STATE_HOME="$ISO/state" XDG_CACHE_HOME="$ISO/cache"
ini="$ISO/config/fgo-arcade-portable/launcher-qt.ini"
envfile="$ISO/config/fgo-steamdeck.env"

# Write the [graphics] keys of one preset; every other setting (volume, language, gamepad, Master slot, the in-game
# [ingame] section) is kept. The 3D render scale is [graphics] renderScale, which the in-game settings menu edits too.
set_graphics() {
    tmp="$ini.tmp.$$"
    { [ -f "$ini" ] && awk 'BEGIN{skip=0} /^\[/{skip=($0=="[graphics]")} !skip' "$ini" || true
      printf '[graphics]\ntargetFps=%s\nunlimitedFps=false\ntaa=%s\nshadowResolution=%s\nbloom=%s\ndepthOfField=%s\nmotionBlur=%s\ngpuDevice=auto\nrenderScale=%s\n' "$@"
    } > "$tmp"
    mv -f "$tmp" "$ini"
}
# Only the render scale (kept with the other [graphics] keys).
set_scale() {
    tmp="$ini.tmp.$$"
    awk -v s="$1" 'BEGIN{g=0;done=0} /^\[/{if(g&&!done){print "renderScale=" s;done=1} g=($0=="[graphics]")}
         g&&/^renderScale=/{if(!done){print "renderScale=" s;done=1};next} {print} END{if(!done){if(!g)print "[graphics]";print "renderScale=" s}}' "$ini" > "$tmp"
    mv -f "$tmp" "$ini"
}
# Earlier packages kept the render scale in isolated/config/fgo-steamdeck.env: carried over once.
if [ -f "$envfile" ] && [ -f "$ini" ] && ! grep -q '^renderScale=' "$ini"; then
    old=$(sed -n 's/^FGO_RENDER_SCALE=\(native\|dynamic\)$/\1/p' "$envfile" | head -n 1)
    [ -z "$old" ] || set_scale "$old"
fi
case "$preset" in
    '') [ -f "$ini" ] || set_graphics 60 off default true true true dynamic ;;   # first start: balanced
    quality) set_graphics 60 native default true true true "${scale:-dynamic}" ;;
    balanced) set_graphics 60 off default true true true "${scale:-dynamic}" ;;
    performance) set_graphics 60 off 1024 true true true "${scale:-dynamic}" ;;
    native3d) set_graphics 60 off default true true true "${scale:-native}" ;;
    90hz) set_graphics 90 off 1024 false false false "${scale:-dynamic}" ;;
    *) echo "unknown preset: $preset (quality, balanced, performance, native3d, 90hz)" >&2; exit 2 ;;
esac
[ -n "$preset" ] || [ -z "$scale" ] || set_scale "$scale"
[ -z "$preset" ] || echo "preset $preset saved in $ini"
# The game reads renderScale from the settings file itself (FGO_SETTINGS_FILE, passed by the launcher); an exported
# FGO_RENDER_SCALE would override what the in-game menu saved.
unset FGO_RENDER_SCALE
export FGO_RENDER_MODE=hdtv720
if [ "$print" = 1 ]; then
    printf 'settings: %s\nMasters and sessions: %s\ncaches: %s\n\n' "$ini" "$ISO/state/fgo-arcade-portable" "$ISO/cache"
    cat "$ini"; exit 0
fi
[ "$launch" = 1 ] || exit 0
[ -x "$PKG/bin/fgo-launcher-rs" ] || { echo "the launcher is missing: $PKG/bin/fgo-launcher-rs" >&2; exit 2; }
cd "$PKG/bin"
exec "$PKG/bin/fgo-launcher-rs"
