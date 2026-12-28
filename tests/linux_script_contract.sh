#!/bin/sh
# Owned shell fixtures: no ELF/game execution. Run under Linux sh or installed Git Bash.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
mkdir -p "$ROOT/build/linux-script-fixtures"
OUT=$(mktemp -d "$ROOT/build/linux-script-fixtures/contract-XXXXXX")
PKG="$OUT/package espace-日本語"
mkdir -p "$PKG/tests/data" "$PKG/bin" "$OUT/unrelated cwd 日本語"
cp "$ROOT/scripts/linux/fgo-selftest.sh" "$ROOT/scripts/linux/fgo-diagnostics.sh" "$ROOT/scripts/linux/fgo-check.sh" "$PKG/"
printf 'owned golden fixture\n' > "$PKG/tests/data/guest_crt_golden.txt"
cat > "$OUT/mock-test" <<'EOF'
#!/bin/sh
set -eu
name=${0##*/}
case "$PWD" in /*/tests/*_tests-*/scratch) ;; *) echo "wrong cwd" >&2; exit 90 ;; esac
[ "$TMPDIR" = "$PWD/tmp" ] && [ "$TMP" = "$TMPDIR" ] && [ "$TEMP" = "$TMPDIR" ] && [ -d "$TMPDIR" ] || exit 98
case "$name" in
profile_store_tests|host_save_tests|ingame_overlay_tests) [ "$#" -eq 1 ] && [ "$1" = "$PWD" ] || exit 91; printf 'owned fixture\n' > "$1/scratch-proof" ;;
guest_crt_tests) [ "$#" -eq 1 ] && [ -r "$1" ] || exit 92; case "$1" in /*) ;; *) exit 93 ;; esac ;;
audio_output_tests)
    [ "$#" -eq 1 ] || exit 94
    case "$1" in
    --device-required) [ "$SDL_AUDIODRIVER" = dummy ] || exit 94 ;;
    --device-unavailable) [ "$SDL_AUDIODRIVER" = fgo-invalid-driver ] || exit 94 ;;
    *) [ "$1" = "$PWD/audio-output-sdl3-test.wav" ] && [ "$SDL_AUDIODRIVER" = fgo-invalid-driver ] || exit 94; printf 'owned fixture\n' > "$1" ;;
    esac ;;
*) [ "$#" -eq 0 ] || exit 95 ;;
esac
if [ "${FGO_FIXTURE_CASE:-pass}" = mixed ]; then
    case "$name" in
    arcade_service_tests) exit 1 ;;
    cabinet_service_tests) echo 'missing fixture dependency' >&2; exit 127 ;;
    credit_configuration_tests) sleep 4 ;;
    title_service_tests) echo 'FGO_TEST_HARDWARE_UNAVAILABLE: mock only' >&2; exit 3 ;;
    local_profile_tests) exit 139 ;;
    esac
fi
if [ "${FGO_FIXTURE_CASE:-pass}" = skipped ] && [ "$name" = arcade_service_tests ]; then printf 'FGO_TEST_SKIPPED: fixture\n'; exit 0; fi
if [ "${FGO_FIXTURE_CASE:-pass}" = invocation ] && [ "$name" = arcade_service_tests ]; then printf 'usage: arcade_service_tests <owned fixture argument>\n' >&2; exit 2; fi
if [ "${FGO_FIXTURE_CASE:-pass}" = assert2 ] && [ "$name" = arcade_service_tests ]; then printf 'owned fixture assertion failed\n' >&2; exit 2; fi
printf 'fixture passed\n'
EOF
tests='arcade_service cabinet_service credit_configuration title_service local_profile local_master local_summon
local_issue local_sortie local_quest local_event language_pack local_play digital_deck cpu_topology
profile_store host_save device_service network_state virtual_lan free_play audio_output portable_bootstrap game_input ingame_overlay
boot_worker_host boot_thread_primitives boot_atomic_memory lift_atomic_native vk_glsl_contract guest_crt display_mode startup_contract win32_memory'
for t in $tests; do cp "$OUT/mock-test" "$PKG/tests/${t}_tests"; chmod +x "$PKG/tests/${t}_tests"; done
cd "$OUT/unrelated cwd 日本語"
sh "$PKG/fgo-selftest.sh" --output "$OUT/pass run 日本語" --timeout 2 > "$OUT/pass.console"
awk -F '\t' 'NR>1 {if($2!="passed" || $3!=0)exit 1;n++} END{if(n!=36)exit 1}' "$OUT/pass run 日本語/results.tsv"
[ "$(find "$OUT/pass run 日本語/tests" -name scratch -type d | wc -l)" -eq 36 ]
[ "$(find "$OUT/pass run 日本語/tests" -name scratch-proof -type f | wc -l)" -eq 3 ]
set +e
FGO_FIXTURE_CASE=mixed sh "$PKG/fgo-selftest.sh" --output "$OUT/mixed" --timeout 1 > "$OUT/mixed.console"
code=$?
set -e
[ "$code" -eq 1 ]
awk -F '\t' 'NR>1 {seen[$2]++} END{if(seen["passed"]!=31 || seen["failed"]!=1 || seen["timeout"]!=1 || seen["missing_dependency"]!=1 || seen["hardware_unavailable"]!=1 || seen["signal_failure"]!=1)exit 1}' "$OUT/mixed/results.tsv"
set +e
FGO_FIXTURE_CASE=skipped sh "$PKG/fgo-selftest.sh" --output "$OUT/skipped" > "$OUT/skipped.console"
code=$?
set -e
[ "$code" -eq 1 ]
grep -q 'arcade_service_tests.*not_exercised' "$OUT/skipped/results.tsv"
set +e
FGO_FIXTURE_CASE=invocation sh "$PKG/fgo-selftest.sh" --output "$OUT/invocation" > "$OUT/invocation.console"
code=$?
set -e
[ "$code" -eq 2 ]
grep -q 'arcade_service_tests.*invocation_error' "$OUT/invocation/results.tsv"
grep -q '1 invocation errors' "$OUT/invocation/summary.txt"
set +e
FGO_FIXTURE_CASE=assert2 sh "$PKG/fgo-selftest.sh" --output "$OUT/assert2" > "$OUT/assert2.console"
code=$?
set -e
[ "$code" -eq 1 ]
grep -q 'arcade_service_tests.*failed' "$OUT/assert2/results.tsv"
# Missing inventory entries and golden data are real non-passes.
mv "$PKG/tests/guest_crt_tests" "$PKG/tests/guest_crt_tests.disabled"
set +e
sh "$PKG/fgo-selftest.sh" --output "$OUT/missing-test" > "$OUT/missing.console"
code=$?
set -e
[ "$code" -eq 2 ]
grep -q 'guest_crt_tests.*missing_test' "$OUT/missing-test/results.tsv"
mv "$PKG/tests/guest_crt_tests.disabled" "$PKG/tests/guest_crt_tests"
mv "$PKG/tests/data/guest_crt_golden.txt" "$PKG/tests/data/golden.disabled"
set +e
sh "$PKG/fgo-selftest.sh" --output "$OUT/missing-golden" > "$OUT/missing-golden.console"
code=$?
set -e
[ "$code" -eq 2 ]
grep -q 'guest_crt_tests.*missing_dependency' "$OUT/missing-golden/results.tsv"
mv "$PKG/tests/data/golden.disabled" "$PKG/tests/data/guest_crt_golden.txt"
# Manifest-only mode must not create its --output directory.
sh "$PKG/fgo-diagnostics.sh" --output "$OUT/no-write-preview" > "$OUT/preview.txt"
[ ! -e "$OUT/no-write-preview" ]
mkdir "$OUT/check-source" "$OUT/session"
cp -R "$OUT/mixed" "$OUT/check-source/selftest"
awk -F '\t' '$2=="invocation_error" {print}' "$OUT/invocation/results.tsv" >> "$OUT/check-source/selftest/results.tsv"
printf 'portable.host_io stage=save-replace status=3 operation=rename-save native_error=13 exists=1 readable=1 writable=0 path="/home/private-person/secret-Master"\nsecret-Master credential=secret-value\nrenderer=vulkan\n' > "$OUT/check-source/preflight.stderr.txt"
printf 'portable.startup stage=profile-open status=3 before_guest=1\nsecret-Master\n' > "$OUT/session/stderr.txt"
cat >> "$OUT/session/stderr.txt" <<'EOF'
[fgo.display] stage=mode requested=auto selected=hdtv720 source=auto display_pixels=1280x800 probe_status=0 display_name="secret-Master" path="/home/private-person/display"
[fgo.display] stage=mode requested=wqhd selected=wqhd source=explicit display_pixels=3840x2160 probe_status=0 account=secret-value
[fgo.display] stage=created driver=x11 render=1280x720 logical=1280x720 pixels=1280x720 display_pixels=1280x800 density=1.000 fullscreen=0 status=0 display_name="secret-Master"
[fgo.display] stage=placed driver=x11 render=1280x720 logical=1280x800 pixels=1280x800 display_pixels=1280x800 density=1.000 fullscreen=0 status=0
[fgo.display] stage=activated driver=x11 render=1280x720 logical=1280x800 pixels=1280x800 display_pixels=1280x800 density=1.000 fullscreen=0 status=0
[fgo.display] stage=boot status=0 surface_status=0 backend=3 render=1280x720 pixels=1280x800 scaled=1 presentable=1 windowed=1
[fgo.display] stage=swapchain backend=3 render=1280x720 pixels=1280x800 drawable=1280x800 status=0 path="/home/private-person/secret-Master"
[fgo.display] stage=mode requested=auto selected=hdtv1080 source=fallback display_pixels=0x0 probe_status=3
[fgo.display] stage=created driver=secret-Master render=/home/private-person logical=secret-value density=secret-value path="/home/private-person"
[fgo.display] stage=secret-Master requested=secret-value selected=secret-Master source=secret-value
owned Vulkan boot display PASS: wqhd render 2560x1440;secret-Master
EOF
printf '2\n' > "$OUT/check-source/exit-status.txt"
mkdir "$OUT/check-source/selftest/tests/private_person_tests-secret"
printf 'secret-Master\n' > "$OUT/check-source/selftest/tests/private_person_tests-secret/stderr.txt"
awk 'BEGIN{for(i=0;i<10001;i++)print "unrecognized fixture line";print "portable.startup stage=profile-open status=99999 before_guest=1"}' > "$OUT/check-source/game.stdout.txt"
awk 'BEGIN{for(i=0;i<6*1024;i++)printf "%01024d",0;print "";print "portable.startup stage=profile-open status=88888 before_guest=1"}' > "$OUT/check-source/game.stderr.txt"
printf 'secret-Master asset bytes\n' > "$OUT/session/boot_run.json"
printf 'secret-Master screenshot bytes\n' > "$OUT/session/present_1.bmp"
sh "$PKG/fgo-diagnostics.sh" --run "$OUT/check-source" --session "$OUT/session" --output "$OUT/diagnostics" --archive > "$OUT/diagnostics.console"
for archive in "$OUT/diagnostics/"*.tar.gz; do
    tar -tzf "$archive" > "$OUT/archive-members.txt"
    if grep -Eq 'scratch|boot_run|present_|private_person|\.fgs|\.bmp' "$OUT/archive-members.txt"; then exit 96; fi
done
if grep -R -E 'secret-Master|secret-value|private-person|/home/|status=99999|status=88888' "$OUT/diagnostics/"*/; then exit 97; fi
grep -R -q 'operation=rename-save native_error=13' "$OUT/diagnostics/"*/logs/
grep -q 'arcade_service_tests.*invocation_error' "$OUT/diagnostics/"*/results.tsv
grep -q '^win32_memory_tests[[:space:]]passed[[:space:]]0' "$OUT/diagnostics/"*/results.tsv
grep -Fq '[fgo.display] stage=mode requested=auto selected=hdtv720 source=auto display_pixels=1280x800 probe_status=0' "$OUT/diagnostics/"*/logs/session.stderr.txt
grep -Fq '[fgo.display] stage=mode requested=wqhd selected=wqhd source=explicit display_pixels=3840x2160 probe_status=0' "$OUT/diagnostics/"*/logs/session.stderr.txt
grep -Fq 'stage=created driver=x11 render=1280x720 logical=1280x720 pixels=1280x720 display_pixels=1280x800 density=1.000 fullscreen=0 status=0' "$OUT/diagnostics/"*/logs/session.stderr.txt
grep -Fq 'stage=boot status=0 surface_status=0 backend=3 render=1280x720 pixels=1280x800 scaled=1 presentable=1 windowed=1' "$OUT/diagnostics/"*/logs/session.stderr.txt
grep -Fq 'stage=swapchain backend=3 render=1280x720 pixels=1280x800 drawable=1280x800 status=0' "$OUT/diagnostics/"*/logs/session.stderr.txt
grep -Fq 'selected=hdtv1080 source=fallback display_pixels=0x0 probe_status=3' "$OUT/diagnostics/"*/logs/session.stderr.txt
# Check must never infer authorization to start the game.
cat > "$PKG/fgo-play.sh" <<'EOF'
#!/bin/sh
if [ "$1" = --preflight ]; then exit "${FGO_FIXTURE_PREFLIGHT_EXIT:-0}"; fi
if [ "$1" = --output-root ]; then
    mkdir -p "$2/build/boot-p2/portable-play-fixture"
    printf 'portable.host_io stage=runtime-config status=3 operation=refuse-link native_error=40 path="/home/secret-Master"\n' > "$2/build/boot-p2/portable-play-fixture/stderr.txt"
    printf '3\n' > "$2/build/boot-p2/portable-play-fixture/exit-status.txt"
fi
printf 'explicit game started\n' > "$FGO_FIXTURE_GAME_MARKER"
printf 'portable.startup stage=guest-enter status=3 before_guest=1\n' >&2
exit 3
EOF
export FGO_FIXTURE_GAME_MARKER="$OUT/game-started"
sh "$PKG/fgo-check.sh" --output "$OUT/check-pass" --timeout 2 > "$OUT/check-pass.console"
[ ! -e "$OUT/game-started" ]
set +e
FGO_FIXTURE_PREFLIGHT_EXIT=2 sh "$PKG/fgo-check.sh" --output "$OUT/check-blocked" --game /owned/fake > "$OUT/check-blocked.console"
code=$?
set -e
[ "$code" -eq 2 ] && [ ! -e "$OUT/game-started" ]
set +e
sh "$PKG/fgo-check.sh" --output "$OUT/check-game" --game /owned/fake > "$OUT/check-game.console" 2>&1
code=$?
set -e
[ "$code" -eq 3 ] && [ -f "$OUT/game-started" ]
[ "$(find "$OUT/check-game/diagnostics" -name '*.tar.gz' | wc -l)" -eq 1 ]
grep -R -q 'stage=runtime-config status=3 operation=refuse-link native_error=40' "$OUT/check-game/diagnostics/"*/logs/session.stderr.txt
# Optional-window checks use a controlled CPU-success fixture; the complete harness above already verified all CPU
# cases. No original executable or owner's slot is present in this fixture.
mkdir -p "$PKG/data" "$OUT/protected game" "$OUT/protected profile"
printf 'owned config fixture\n' > "$PKG/data/runtime.cfg"
printf 'preserve owned game marker\n' > "$OUT/protected game/marker.txt"
printf 'preserve owned profile marker\n' > "$OUT/protected profile/marker.txt"
cat > "$PKG/fgo-selftest.sh" <<'EOF'
#!/bin/sh
while [ "$#" -gt 0 ]; do
    case "$1" in --output) mkdir -p "$2"; printf 'test\tstatus\texit_code\tduration_seconds\n' > "$2/results.tsv"; shift 2 ;; *) shift ;; esac
done
exit 0
EOF
cat > "$PKG/tests/boot_display_tests" <<'EOF'
#!/bin/sh
set -eu
[ "$#" -eq 4 ] && [ "$1" = vulkan ] && [ "$2" = "$FGO_DISPLAY_FIXTURE_PACKAGE/data" ] && [ -r "$2/runtime.cfg" ] || exit 90
mode=$4
case "$3" in /*/display/"$mode"-*/output) ;; *) exit 91 ;; esac
[ "$PWD" = "${3%/output}/scratch" ] && [ "$FGO_OUTPUT_ROOT" = "$3" ] || exit 92
[ "$FGO_HOST_WINDOW" = sdl3 ] && [ "$FGO_RENDERER_FALLBACK" = 0 ] && [ "$FGO_RENDER_MODE" = "$mode" ] || exit 93
[ "$FGO_SHADER_CACHE" = "$3/cache/shaders" ] && [ "$TMPDIR" = "$PWD/tmp" ] && [ "$TMP" = "$TMPDIR" ] && [ "$TEMP" = "$TMPDIR" ] || exit 94
for key in FGO_WORK_ROOT FGO_PORTABLE_PROFILE_DIR FGO_PORTABLE_PLAY FGO_PORTABLE_LOCAL_SUMMON FGO_LANGUAGE_PACK FGO_INPUT_CONFIG; do
    eval 'value=${'"$key"'-}'
    [ -z "$value" ] || exit 95
done
printf '%s\t%s\t%s\n' "$mode" "$PWD" "$3" >> "$FGO_DISPLAY_FIXTURE_RECORDS"
if [ "${FGO_DISPLAY_FIXTURE_CASE:-pass}" = mixed ]; then
    case "$mode" in
    hdtv720) printf 'boot display line 99: owned fixture assertion\n' >&2; exit 1 ;;
    hdtv1080) printf 'FGO_TEST_HARDWARE_UNAVAILABLE: owned mock only\n'; exit 3 ;;
    wqhd) sleep 4 ;;
    esac
fi
if [ "${FGO_DISPLAY_FIXTURE_CASE:-pass}" = driver ]; then printf 'VK_ERROR_INCOMPATIBLE_DRIVER: owned mock error\n' >&2; exit 1; fi
if [ "${FGO_DISPLAY_FIXTURE_CASE:-pass}" = skipped ] && [ "$mode" = hdtv720 ]; then printf 'FGO_TEST_SKIPPED: owned mock only\n'; exit 0; fi
case "$mode" in hdtv720) size=1280x720 ;; hdtv1080) size=1920x1080 ;; wqhd) size=2560x1440 ;; *) exit 96 ;; esac
printf '[fgo.display] stage=created driver=x11 render=%s logical=1280x800 pixels=1280x800 display_pixels=1280x800 density=1.000 fullscreen=0 status=0 path="/home/secret-Master"\n' "$size" >&2
printf 'owned Vulkan boot display PASS: %s render %s; owned fixture only\n' "$mode" "$size"
EOF
chmod +x "$PKG/tests/boot_display_tests"
export FGO_DISPLAY_FIXTURE_PACKAGE="$PKG" FGO_DISPLAY_FIXTURE_RECORDS="$OUT/display-invocations.tsv"
export FGO_WORK_ROOT="$OUT/protected game" FGO_PORTABLE_PROFILE_DIR="$OUT/protected profile" FGO_PORTABLE_PLAY=1 FGO_PORTABLE_LOCAL_SUMMON=1
export FGO_LANGUAGE_PACK="$OUT/protected game/language" FGO_INPUT_CONFIG="$OUT/protected profile/input"
mv "$OUT/game-started" "$OUT/game-started.previous"
sh "$PKG/fgo-check.sh" --output "$OUT/display-pass" --display > "$OUT/display-pass.console"
[ ! -e "$OUT/game-started" ]
awk -F '\t' 'NR>1{if($2!="passed"||$3!=0)exit 1;n++}END{if(n!=3)exit 1}' "$OUT/display-pass/display.tsv"
[ "$(cut -f2 "$OUT/display-invocations.tsv" | sort -u | wc -l)" -eq 3 ]
set +e
FGO_DISPLAY_FIXTURE_CASE=mixed sh "$PKG/fgo-check.sh" --output "$OUT/display-mixed" --display --display-timeout 1 --game /owned/fake > "$OUT/display-mixed.console"
code=$?
set -e
[ "$code" -eq 1 ] && [ ! -e "$OUT/game-started" ]
awk -F '\t' 'NR>1{seen[$2]++}END{if(seen["failed"]!=1||seen["hardware_unavailable"]!=1||seen["timeout"]!=1)exit 1}' "$OUT/display-mixed/display.tsv"
grep -q 'blocked_by_checks' "$OUT/display-mixed/check.tsv"
for directory in "$OUT/display-mixed/diagnostics/"*/; do
    awk -F '\t' 'NR>1{if(NF!=4)exit 1;n++}END{if(n!=3)exit 1}' "$directory/display.tsv"
    grep -q 'boot_display source_line=99' "$directory/logs/display-hdtv720.stderr.txt"
done
set +e
FGO_DISPLAY_FIXTURE_CASE=driver sh "$PKG/fgo-check.sh" --output "$OUT/display-driver" --display --game /owned/fake > "$OUT/display-driver.console"
code=$?
set -e
[ "$code" -eq 1 ] && [ ! -e "$OUT/game-started" ]
awk -F '\t' 'NR>1{if($2!="failed"||$3!=1)exit 1;n++}END{if(n!=3)exit 1}' "$OUT/display-driver/display.tsv"
set +e
FGO_DISPLAY_FIXTURE_CASE=skipped sh "$PKG/fgo-check.sh" --output "$OUT/display-skipped" --display --game /owned/fake > "$OUT/display-skipped.console"
code=$?
set -e
[ "$code" -eq 1 ] && [ ! -e "$OUT/game-started" ]
grep -q 'hdtv720.*not_exercised' "$OUT/display-skipped/display.tsv"
grep -R -q 'owned_display mode=wqhd render=2560x1440 result=passed' "$OUT/display-skipped/diagnostics/"*/logs/
if grep -R -E 'secret-Master|/home/|protected profile|protected game' "$OUT/display-skipped/diagnostics/"*/; then exit 97; fi
set +e
sh "$PKG/fgo-check.sh" --output "$OUT/display-game" --display --game /owned/fake > "$OUT/display-game.console" 2>&1
code=$?
set -e
[ "$code" -eq 3 ] && [ -f "$OUT/game-started" ]
[ "$(cat "$OUT/protected game/marker.txt")" = 'preserve owned game marker' ]
[ "$(cat "$OUT/protected profile/marker.txt")" = 'preserve owned profile marker' ]
printf 'Shell fixture contracts passed; retained evidence: %s\n' "$OUT"
