#!/bin/sh
# One-command local validation. Startup occurs only with an explicit --game request.
# Usage: fgo-check.sh [--output NEW-DIR] [--timeout SECONDS] [--display [--display-timeout SECONDS]]
#                     [--game DIR [fgo-play options]]
set -u
umask 077
PKG=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 2
output=; limit=600; display_requested=0; display_limit=60
die() { printf '%s\n' "$*" >&2; exit 2; }
while [ "$#" -gt 0 ]; do
    case "$1" in
    --output|--timeout|--display-timeout)
        [ "$#" -ge 2 ] && [ -n "$2" ] || die "$1 needs a value"
        case "$1" in --output) output=$2 ;; --timeout) limit=$2 ;; --display-timeout) display_limit=$2 ;; esac; shift 2 ;;
    --display) display_requested=1; shift ;;
    --game) [ "$#" -ge 2 ] && [ -n "$2" ] || die '--game needs a directory'; break ;;
    -h|--help) sed -n '2,4p' "$0"; exit 0 ;;
    *) die 'put check options before --game; see --help' ;;
    esac
done
case "$limit" in ''|*[!0-9]*|0) die '--timeout must be a positive integer' ;; esac
case "$display_limit" in ''|*[!0-9]*|0) die '--display-timeout must be a positive integer' ;; esac
if [ -z "$output" ]; then
    base=${XDG_STATE_HOME:-${HOME:?HOME or XDG_STATE_HOME is required}/.local/state}/fgo-arcade-portable/checks
    case "$base" in /*) ;; *) die 'XDG_STATE_HOME must be absolute' ;; esac
    mkdir -p -- "$base" || exit 2
    output=$(mktemp -d "$base/check-$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX") || exit 2
else
    [ ! -e "$output" ] && [ ! -L "$output" ] || die '--output must name a new directory'
    mkdir -p -- "$output" || exit 2
fi
OUT=$(CDPATH= cd -- "$output" && pwd -P) || exit 2
printf 'Check logs: %s\n' "$OUT"
sh "$PKG/fgo-play.sh" --preflight > "$OUT/preflight.stdout.txt" 2> "$OUT/preflight.stderr.txt"
preflight=$?
cat "$OUT/preflight.stdout.txt"; cat "$OUT/preflight.stderr.txt" >&2
sh "$PKG/fgo-selftest.sh" --output "$OUT/selftest" --timeout "$limit" > "$OUT/selftest.stdout.txt" 2> "$OUT/selftest.stderr.txt"
selftest=$?
cat "$OUT/selftest.stdout.txt"; cat "$OUT/selftest.stderr.txt" >&2
code=0; game=not_requested
if [ "$preflight" -ne 0 ]; then code=$preflight; fi
if [ "$selftest" -ne 0 ] && [ "$code" -eq 0 ]; then code=$selftest; fi
display=not_requested; display_exit=0
if [ "$display_requested" -eq 1 ]; then
    display=requested
    mkdir -- "$OUT/display" || exit 2
    printf 'mode\tstatus\texit_code\tduration_seconds\tstdout\tstderr\toutput\n' > "$OUT/display.tsv"
    display_fail=0; display_env=0
    for mode in hdtv720 hdtv1080 wqhd; do
        work=$(mktemp -d "$OUT/display/$mode-XXXXXX") || exit 2
        rel=${work#"$OUT/"}
        mkdir -p -- "$work/scratch/tmp" "$work/output/cache/shaders" || exit 2
        : > "$work/stdout.txt"; : > "$work/stderr.txt"
        started=$(date +%s); result=0; status=passed
        if [ ! -x "$PKG/tests/boot_display_tests" ]; then
            result=127; status=missing_test
            printf '%s\n' 'required owned boot_display_tests executable is missing' > "$work/stderr.txt"
        elif ! command -v timeout >/dev/null 2>&1 || [ ! -r "$PKG/data/runtime.cfg" ]; then
            result=127; status=missing_dependency
            printf '%s\n' 'timeout and readable packaged data/runtime.cfg are required' > "$work/stderr.txt"
        else
            (
                CDPATH= cd -- "$work/scratch" || exit 2
                # This owned window test receives no game image, slot, user input config or language pack.
                unset FGO_WORK_ROOT FGO_PORTABLE_PROFILE_DIR FGO_PORTABLE_PLAY FGO_PORTABLE_LOCAL_SUMMON
                unset FGO_PORTABLE_OWNED_CLICK FGO_PORTABLE_OWNED_TERMS FGO_PORTABLE_OWNED_RETURNING FGO_PORTABLE_OWNED_BATTLE FGO_PORTABLE_MASTER_SEED
                unset FGO_LANGUAGE FGO_LANGUAGE_PACK FGO_INPUT_CONFIG FGO_FSR1_DIR FGO_VK_SCALER
                export FGO_HOST_WINDOW=sdl3 FGO_RENDERER_FALLBACK=0 FGO_RENDER_MODE="$mode"
                export FGO_OUTPUT_ROOT="$work/output" FGO_SHADER_CACHE="$work/output/cache/shaders"
                export TMPDIR="$work/scratch/tmp" TMP="$work/scratch/tmp" TEMP="$work/scratch/tmp"
                LC_ALL=C timeout --verbose --kill-after=5 "$display_limit" "$PKG/tests/boot_display_tests" vulkan "$PKG/data" "$work/output" "$mode"
            ) > "$work/stdout.txt" 2> "$work/stderr.txt"
            result=$?
            case "$result" in
            0) if grep -Eiq '^FGO_TEST_HARDWARE_UNAVAILABLE([ :]|$)' "$work/stdout.txt" "$work/stderr.txt"; then status=hardware_unavailable
               elif grep -Eiq '^FGO_TEST_SKIPPED([ :]|$)|(^|[[:space:]])skipped([[:space:]:;,.]|$)' "$work/stdout.txt" "$work/stderr.txt"; then status=not_exercised
               elif ! grep -Eq "^owned Vulkan boot display PASS: $mode render [0-9]+x[0-9]+;" "$work/stdout.txt"; then status=not_exercised
               fi ;;
            124) status=timeout ;;
            126) status=unsupported_binary ;;
            127) status=missing_dependency ;;
            *) status=failed
               if [ "$result" -eq 137 ] && grep -Eq '^timeout: sending signal (TERM|KILL)' "$work/stderr.txt"; then status=timeout
               elif [ "$result" -eq 2 ] && grep -Eq '^[Uu]sage:' "$work/stdout.txt" "$work/stderr.txt"; then status=invocation_error
               elif grep -Eiq 'error while loading shared libraries|cannot open shared object file' "$work/stderr.txt"; then status=missing_dependency
               elif [ "$result" -eq 3 ] && grep -Eiq '^FGO_TEST_HARDWARE_UNAVAILABLE([ :]|$)' "$work/stdout.txt" "$work/stderr.txt"; then status=hardware_unavailable
               elif [ "$result" -gt 128 ]; then status=signal_failure; fi ;;
            esac
        fi
        elapsed=$(( $(date +%s) - started ))
        printf '%s\n' "$result" > "$work/exit-status.txt"
        printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$mode" "$status" "$result" "$elapsed" "$rel/stdout.txt" "$rel/stderr.txt" "$rel/output" >> "$OUT/display.tsv"
        printf 'Owned display %-9s %-21s exit=%s (%ss)\n' "$mode" "$status" "$result" "$elapsed"
        case "$status" in passed) ;; missing_test|missing_dependency|unsupported_binary|invocation_error) display_env=$((display_env+1)) ;; *) display_fail=$((display_fail+1)) ;; esac
    done
    if [ "$display_fail" -gt 0 ]; then display_exit=1
    elif [ "$display_env" -gt 0 ]; then display_exit=2; fi
    if [ "$display_exit" -ne 0 ] && [ "$code" -eq 0 ]; then code=$display_exit; fi
fi
if [ "$#" -gt 0 ]; then
    if [ "$code" -eq 0 ]; then
        game=requested
        sh "$PKG/fgo-play.sh" --output-root "$OUT/game" "$@" > "$OUT/game.stdout.txt" 2> "$OUT/game.stderr.txt"
        code=$?
        cat "$OUT/game.stdout.txt"; cat "$OUT/game.stderr.txt" >&2
    else game=blocked_by_checks; fi
fi
printf '%s\n' "$code" > "$OUT/exit-status.txt"
printf 'preflight_exit\tselftest_exit\tdisplay\tdisplay_exit\tgame\texit_code\n%s\t%s\t%s\t%s\t%s\t%s\n' "$preflight" "$selftest" "$display" "$display_exit" "$game" "$code" > "$OUT/check.tsv"
printf '{"schema":2,"preflight_exit":%s,"selftest_exit":%s,"display":"%s","display_exit":%s,"game":"%s","exit_code":%s}\n' "$preflight" "$selftest" "$display" "$display_exit" "$game" "$code" > "$OUT/check.json"
printf 'Preflight exit %s; selftest exit %s; display %s (exit %s); game %s; overall exit %s.\n' "$preflight" "$selftest" "$display" "$display_exit" "$game" "$code" | tee "$OUT/summary.txt"
if [ "$code" -ne 0 ]; then
    # This command explicitly requests one archive on failure; the collector itself defaults to preview only.
    set -- --run "$OUT" --output "$OUT/diagnostics" --archive
    if [ -d "$OUT/game" ] && [ ! -L "$OUT/game" ] &&
       [ -d "$OUT/game/build" ] && [ ! -L "$OUT/game/build" ] &&
       [ -d "$OUT/game/build/boot-p2" ] && [ ! -L "$OUT/game/build/boot-p2" ]; then
        for session_dir in "$OUT/game/build/boot-p2/portable-play-"*; do
            [ -d "$session_dir" ] && [ ! -L "$session_dir" ] || continue
            # This is the exact fresh output root requested for this one check invocation.
            set -- "$@" --session "$session_dir"
            break
        done
    fi
    sh "$PKG/fgo-diagnostics.sh" "$@"
    diag=$?
    if [ "$diag" -ne 0 ]; then printf 'Diagnostic collection failed (exit %s); raw logs remain at %s\n' "$diag" "$OUT" >&2; fi
else printf '%s\n' 'Checks passed. Original Linux gameplay is established only by an actual game session.'; fi
exit "$code"
