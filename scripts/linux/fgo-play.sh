#!/bin/sh
# Native Linux Vulkan session. Game data is read only; new Master records stay in this unique session.
# Usage: fgo-play.sh --game DIR [--profile SLOT] [--session NAME] [--output-root DIR]
#                    [--auto-register] [--english [--pack DIR]]
#        fgo-play.sh --preflight    dependencies only; no game, profile or window is opened
# --game accepts an installation root, App directory or ago.exe.
# State: $XDG_STATE_HOME/fgo-arcade-portable (default ~/.local/state/fgo-arcade-portable).
# --output-root / FGO_OUTPUT_ROOT overrides state; cache respects FGO_SHADER_CACHE / XDG_CACHE_HOME.
# FGO_RENDER_MODE defaults to auto (display-based original mode selection); explicit modes are preserved.
set -eu
umask 077
PKG=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
game=; profile=; name=; auto=0; english=0; pack=; output=${FGO_OUTPUT_ROOT:-}; preflight=0
die() { printf '%s\n' "$*" >&2; exit 2; }
while [ "$#" -gt 0 ]; do
    case "$1" in
    --game|--profile|--session|--pack|--output-root)
        [ "$#" -ge 2 ] && [ -n "$2" ] || die "$1 needs a value"
        case "$1" in --game) game=$2 ;; --profile) profile=$2 ;; --session) name=$2 ;; --pack) pack=$2 ;; --output-root) output=$2 ;; esac
        shift 2 ;;
    --auto-register) auto=1; shift ;;
    --english) english=1; shift ;;
    --preflight) preflight=1; shift ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) die "unknown option: $1 (--help)" ;;
    esac
done
if [ -n "$name" ]; then case "$name" in *[!a-zA-Z0-9_-]*) die '--session uses letters, digits, hyphen or underscore' ;; esac; fi
[ -z "$pack" ] || [ "$english" = 1 ] || die '--pack requires --english'
if [ "$preflight" = 1 ]; then
    [ -z "$game$profile$pack$name" ] && [ "$auto$english" = 00 ] || die '--preflight cannot start a session'
    printf 'renderer=vulkan\narchitecture=%s\nkernel=%s\n' "$(uname -m)" "$(uname -s)"
    code=0
    [ "$(uname -s)" = Linux ] || { echo 'environment: native Linux required'; code=2; }
    [ "$(uname -m)" = x86_64 ] || { echo 'environment: x86_64 required'; code=2; }
    for tool in flock mktemp timeout realpath; do command -v "$tool" >/dev/null 2>&1 || { echo "missing dependency: $tool"; code=2; }; done
    for program in "$PKG/bin/fgo-arcade-portable" "$PKG/bin/fgo-profiles"; do
        [ -x "$program" ] || { echo "missing executable: $(basename "$program")"; code=2; continue; }
        if command -v ldd >/dev/null 2>&1; then
            deps=$(timeout --kill-after=5 30 ldd "$program" 2>&1) || { printf '%s\n' "$deps"; code=2; continue; }
            printf '%s\n' "$deps"
            if printf '%s\n' "$deps" | grep -q 'not found'; then code=2; fi
        else echo 'dependency inspection unavailable: ldd'; code=2; fi
    done
    [ -r "$PKG/data/runtime.cfg" ] || { echo 'missing runtime.cfg'; code=2; }
    if command -v vulkaninfo >/dev/null 2>&1; then timeout --kill-after=5 40 sh "$PKG/check-vulkan-features.sh" || code=2
    else echo 'Vulkan capability probe unavailable: vulkaninfo (game initialization remains the actual test)'; fi
    exit "$code"
fi
[ -n "$game" ] || die '--game DIR is required (installation root, App directory or ago.exe)'
if [ -f "$game" ]; then
    [ "$(basename "$game")" = ago.exe ] || die '--game file must be ago.exe'
    game=$(dirname "$game")
elif [ ! -f "$game/ago.exe" ] && [ -f "$game/App/ago.exe" ]; then game=$game/App
fi
[ -r "$game/ago.exe" ] || die 'no readable ago.exe in --game directory (or its App directory)'
GAME=$(CDPATH= cd -- "$game" && pwd -P)
if [ -n "$profile" ]; then [ -d "$profile" ] || die '--profile must be an existing slot directory'; profile=$(CDPATH= cd -- "$profile" && pwd -P); fi
if [ -n "$pack" ]; then [ -d "$pack" ] || die '--pack must be an existing directory'; pack=$(CDPATH= cd -- "$pack" && pwd -P); fi
[ -x "$PKG/bin/fgo-arcade-portable" ] || die 'runner missing or not executable'
command -v flock >/dev/null 2>&1 || die 'missing dependency: flock'
command -v realpath >/dev/null 2>&1 || die 'missing dependency: realpath'
if [ -z "$output" ]; then
    state=${XDG_STATE_HOME:-${HOME:?HOME or XDG_STATE_HOME required}/.local/state}
    output=$state/fgo-arcade-portable
fi
case "$output" in /*) ;; *) die 'FGO_OUTPUT_ROOT / --output-root must be absolute' ;; esac
case "$output" in *'/../'*|*'/./'*|*/..|*/.) die 'output root must have no dot components' ;; esac
separate_from_game() {
    [ "$1" != / ] || die 'writable root must not be /'
    case "$1" in "$GAME"|"$GAME"/*) die 'writable root must be separate from game data' ;; esac
    case "$GAME" in "$1"|"$1"/*) die 'game data must be separate from writable root' ;; esac
}
OUTPUT=$(realpath -m -- "$output") || die 'output root cannot be resolved'
separate_from_game "$OUTPUT"
if [ -n "$profile" ]; then separate_from_game "$profile"; fi
cache=${FGO_SHADER_CACHE:-${XDG_CACHE_HOME:-${HOME:?HOME or XDG_CACHE_HOME required}/.cache}/fgo-arcade-portable/shaders}
case "$cache" in /*) ;; *) die 'FGO_SHADER_CACHE / XDG_CACHE_HOME must be absolute' ;; esac
cache=$(realpath -m -- "$cache") || die 'shader cache cannot be resolved'
separate_from_game "$cache"
mkdir -p -- "$OUTPUT"
# Per-user lock is outside the installation. Explicit slots also hold the runtime slot lock.
exec 9>"$OUTPUT/.instance.lock"
flock -n 9 || die 'another session uses this output root; close it first'
parent=$OUTPUT/build/boot-p2
mkdir -p -- "$parent"
if [ -n "$name" ]; then
    case "$name" in *[!a-zA-Z0-9_-]*) die '--session uses letters, digits, hyphen or underscore' ;; esac
    OUT=$parent/portable-play-$name
    mkdir -- "$OUT" || die 'session already exists or cannot be created; nothing was overwritten'
else OUT=$(mktemp -d "$parent/portable-play-$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX"); fi
mkdir -p -- "$OUT/state" "$OUT/cache" "$OUT/log" "$cache"
export FGO_WORK_ROOT="$(dirname "$GAME")" FGO_OUTPUT_ROOT="$OUTPUT" FGO_SHADER_CACHE="$cache"
export FGO_RENDER_MODE="${FGO_RENDER_MODE:-auto}"
# The game as recompiled on this machine by the launcher (fgo-launcher-rs --prepare <game>).
if [ -z "${FGO_GAME_CODE:-}" ]; then
    made=${XDG_STATE_HOME:-${HOME:?}/.local/state}/fgo-arcade-portable/game-code
    FGO_GAME_CODE=$(ls -t "$made"/*/libfgo-game.so 2>/dev/null | head -n 1)
    [ -n "$FGO_GAME_CODE" ] || die "the game is not prepared yet: open the launcher once, or run $PKG/bin/fgo-launcher-rs --prepare \"$GAME\""
fi
export FGO_GAME_CODE
if [ -z "${FGO_FSR1_DIR:-}" ] && [ -r "$PKG/share/fsr1/ffx_fsr1.h" ]; then export FGO_FSR1_DIR="$PKG/share/fsr1"; fi
export FGO_PORTABLE_PLAY=1 FGO_PORTABLE_LOCAL_SUMMON=1 FGO_BOOT_FRAMES=0 FGO_BOOT_STARTUP_PASSES=0 FGO_BOOT_UNWIND_SELFTEST=0
unset FGO_PORTABLE_OWNED_CLICK FGO_PORTABLE_OWNED_TERMS FGO_PORTABLE_OWNED_RETURNING FGO_PORTABLE_OWNED_BATTLE FGO_PORTABLE_MASTER_SEED
if [ "$auto" = 1 ]; then export FGO_PORTABLE_OWNED_CLICK=1 FGO_PORTABLE_OWNED_TERMS=1; fi
if [ -n "$profile" ]; then export FGO_PORTABLE_PROFILE_DIR="$profile"; echo 'explicit Master slot selected (writer lock required)'
else unset FGO_PORTABLE_PROFILE_DIR; echo 'new Master: original registration; records isolated in this session'; fi
if [ "$english" = 1 ]; then export FGO_LANGUAGE=en; if [ -n "$pack" ]; then export FGO_LANGUAGE_PACK="$pack"; fi; fi
printf 'game: %s/ago.exe (read only)\noutput: %s\nrenderer=vulkan\n' "$GAME" "$OUT"
started=$(date +%s)
set +e
"$PKG/bin/fgo-arcade-portable" portable vulkan "$GAME/ago.exe" "$PKG/data" "$OUT" > "$OUT/stdout.txt" 2> "$OUT/stderr.txt"
code=$?
set -e
printf '%s\n' "$code" > "$OUT/exit-status.txt"
printf '\nsession ended after %s s, exit code %s\n' "$(( $(date +%s) - started ))" "$code"
grep -h 'PORTABLE session ended\|whole BOOT' "$OUT/stdout.txt" 2>/dev/null | sed 's/^/  /' || true
if [ "$code" -ne 0 ]; then echo 'last startup diagnostics:'; tail -n 20 "$OUT/stderr.txt" | sed 's/^/  /'; fi
exit "$code"
