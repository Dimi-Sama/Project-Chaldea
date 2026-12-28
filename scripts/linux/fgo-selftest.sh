#!/bin/sh
# Run every packaged owned contract, without game data. Raw logs and scratch are kept locally.
# Usage: fgo-selftest.sh [--output NEW-DIR] [--timeout SECONDS] [--package DIR]
set -u
umask 077
PKG=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P) || exit 2
output=; limit=600
die() { printf '%s\n' "$*" >&2; exit 2; }
while [ "$#" -gt 0 ]; do
    case "$1" in
    --output|--timeout|--package)
        [ "$#" -ge 2 ] && [ -n "$2" ] || die "$1 needs a value"
        case "$1" in --output) output=$2 ;; --timeout) limit=$2 ;; --package) PKG=$2 ;; esac
        shift 2 ;;
    -h|--help) sed -n '2,3p' "$0"; exit 0 ;;
    *) die "unknown option: $1" ;;
    esac
done
case "$limit" in ''|*[!0-9]*|0) die '--timeout must be a positive integer' ;; esac
PKG=$(CDPATH= cd -- "$PKG" && pwd -P) || die 'package directory unavailable'
if [ -z "$output" ]; then
    base=${XDG_STATE_HOME:-${HOME:?HOME or XDG_STATE_HOME is required}/.local/state}/fgo-arcade-portable/selftests
    case "$base" in /*) ;; *) die 'XDG_STATE_HOME must be absolute' ;; esac
    mkdir -p -- "$base" || die 'cannot create selftest state directory'
    output=$(mktemp -d "$base/selftest-$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX") || exit 2
else
    [ ! -e "$output" ] && [ ! -L "$output" ] || die '--output must name a new directory (logs are never overwritten)'
    mkdir -p -- "$output" || die 'cannot create output directory'
fi
OUT=$(CDPATH= cd -- "$output" && pwd -P) || exit 2
mkdir -- "$OUT/tests" || exit 2
# Explicit inventory: a missing executable is an error, never a silently skipped glob.
tests='arcade_service cabinet_service credit_configuration title_service local_profile local_master local_summon
local_issue local_sortie local_quest local_event language_pack local_play digital_deck cpu_topology
profile_store host_save device_service network_state virtual_lan free_play audio_output portable_bootstrap game_input ingame_overlay
boot_worker_host boot_thread_primitives boot_atomic_memory lift_atomic_native vk_glsl_contract guest_crt display_mode startup_contract win32_memory
audio_output_dummy_device audio_output_unavailable_device'
printf 'test\tstatus\texit_code\tduration_seconds\tstdout\tstderr\tscratch\n' > "$OUT/results.tsv"
pass=0; fail=0; dependency=0; timeouts=0; hardware=0; notrun=0; invocation=0
printf 'Selftests: %s\n' "$OUT"
for short in $tests; do
    name=${short}_tests
    executable=$name
    case "$short" in audio_output_dummy_device|audio_output_unavailable_device) executable=audio_output_tests ;; esac
    work=$(mktemp -d "$OUT/tests/$name-XXXXXX") || exit 2
    rel=${work#"$OUT/"}
    mkdir -p -- "$work/scratch/tmp" || exit 2
    : > "$work/stdout.txt"; : > "$work/stderr.txt"
    set --
    case "$short" in
    guest_crt) set -- "$PKG/tests/data/guest_crt_golden.txt" ;;
    audio_output) set -- "$work/scratch/audio-output-sdl3-test.wav" ;;
    audio_output_dummy_device) set -- --device-required ;;
    audio_output_unavailable_device) set -- --device-unavailable ;;
    profile_store|host_save|ingame_overlay) set -- "$work/scratch" ;;
    esac
    start=$(date +%s); code=0; status=passed
    if [ ! -x "$PKG/tests/$executable" ]; then
        status=missing_test; code=127
        printf 'required test executable missing or not executable: %s\n' "$executable" > "$work/stderr.txt"
    elif ! command -v timeout >/dev/null 2>&1; then
        status=missing_dependency; code=127
        printf '%s\n' 'timeout is required to run bounded tests; no test was started' > "$work/stderr.txt"
    elif [ "$short" = guest_crt ] && [ ! -r "$1" ]; then
        status=missing_dependency; code=127
        printf '%s\n' 'required guest_crt_golden.txt is missing or unreadable' > "$work/stderr.txt"
    else
        (
            CDPATH= cd -- "$work/scratch" || exit 2
            export TMPDIR="$work/scratch/tmp" TMP="$work/scratch/tmp" TEMP="$work/scratch/tmp"
            case "$short" in
            audio_output|audio_output_unavailable_device) export SDL_AUDIODRIVER=fgo-invalid-driver ;;
            audio_output_dummy_device) export SDL_AUDIODRIVER=dummy ;;
            esac
            LC_ALL=C timeout --verbose --kill-after=10 "$limit" "$PKG/tests/$executable" "$@"
        ) > "$work/stdout.txt" 2> "$work/stderr.txt"
        code=$?
        case "$code" in
        0) status=passed
           if grep -Eiq '^FGO_TEST_HARDWARE_UNAVAILABLE([ :]|$)|no output device.*skipped' "$work/stdout.txt" "$work/stderr.txt"; then status=hardware_unavailable
           elif grep -Eiq '^FGO_TEST_SKIPPED([ :]|$)|(^|[[:space:]])skipped([[:space:]:;,.]|$)' "$work/stdout.txt" "$work/stderr.txt"; then status=not_exercised
           fi ;;
        124) status=timeout ;;
        126) status=unsupported_binary ;;
        127) status=missing_dependency ;;
        *) status=failed
           if [ "$code" -eq 2 ] && grep -Eq '^[Uu]sage:' "$work/stdout.txt" "$work/stderr.txt"; then status=invocation_error
           elif [ "$code" -eq 137 ] && grep -Eq '^timeout: sending signal (TERM|KILL)' "$work/stderr.txt"; then status=timeout
           elif grep -Eiq 'error while loading shared libraries|cannot open shared object file|GLIBC[^ ]*.*not found|GLIBCXX[^ ]*.*not found' "$work/stderr.txt"; then status=missing_dependency
           elif grep -Eiq '^FGO_TEST_HARDWARE_UNAVAILABLE([ :]|$)' "$work/stdout.txt" "$work/stderr.txt"; then status=hardware_unavailable
           elif [ "$code" -gt 128 ]; then status=signal_failure
           fi ;;
        esac
    fi
    seconds=$(( $(date +%s) - start ))
    printf '%s\n' "$code" > "$work/exit-status.txt"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$name" "$status" "$code" "$seconds" "$rel/stdout.txt" "$rel/stderr.txt" "$rel/scratch" >> "$OUT/results.tsv"
    printf '%-38s %-21s exit=%s (%ss)\n' "$name" "$status" "$code" "$seconds"
    case "$status" in
    passed) pass=$((pass+1)) ;;
    timeout) timeouts=$((timeouts+1)) ;;
    missing_dependency) dependency=$((dependency+1)) ;;
    missing_test) notrun=$((notrun+1)) ;;
    invocation_error) invocation=$((invocation+1)) ;;
    hardware_unavailable) hardware=$((hardware+1)) ;;
    *) fail=$((fail+1)) ;;
    esac
done
# The fixed schema contains relative artifact paths only. Escape all strings rather than interpolating JSON.
awk -F '\t' '
function quote(s, t) { t=s; gsub(/\\/, "\\\\", t); gsub(/"/, "\\\"", t); gsub(/\r/, "\\r", t); gsub(/\t/, "\\t", t); return "\"" t "\"" }
BEGIN { print "{\"schema\":1,\"expected_executables\":34,\"expected_tests\":36,\"tests\":[" }
NR>1 { if(n++) printf ",\n"; printf "{\"test\":%s,\"status\":%s,\"exit_code\":%d,\"duration_seconds\":%d,\"stdout\":%s,\"stderr\":%s,\"scratch\":%s}", quote($1),quote($2),$3,$4,quote($5),quote($6),quote($7) }
END { print "\n]}" }' "$OUT/results.tsv" > "$OUT/results.json" || exit 2
{
    printf '36 required cases (34 executables): %s passed, %s failed, %s timed out, %s missing dependencies, %s missing tests, %s unavailable hardware, %s invocation errors.\n' "$pass" "$fail" "$timeouts" "$dependency" "$notrun" "$hardware" "$invocation"
    printf '%s\n' 'All raw stdout/stderr, exit statuses and private scratch are retained in this directory.'
    printf '%s\n' 'Passing owned contracts does not establish hardware audio, Vulkan rendering or original game boot.'
} > "$OUT/summary.txt"
cat "$OUT/summary.txt"
[ "$pass" -eq 36 ] && exit 0
if [ "$fail" -gt 0 ] || [ "$timeouts" -gt 0 ] || [ "$hardware" -gt 0 ]; then exit 1; fi
exit 2
