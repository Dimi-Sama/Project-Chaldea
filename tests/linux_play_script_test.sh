#!/bin/sh
# Owned launcher fixtures only. The runner, dependency probes and flock are controlled mocks; no ELF or game is run.
# Usage: sh tests/linux_play_script_test.sh [launcher] [scratch-parent]
set -eu
umask 077
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
launcher=${1:-$test_dir/../scripts/linux/fgo-play.sh}
launcher=$(CDPATH= cd -- "$(dirname -- "$launcher")" && pwd -P)/$(basename -- "$launcher")
scratch_parent=${2:-${TMPDIR:-/tmp}}
mkdir -p -- "$scratch_parent"
scratch_parent=$(CDPATH= cd -- "$scratch_parent" && pwd -P)
fixture=$(mktemp -d "$scratch_parent/fgo-play-owned-XXXXXX")
user_tree=$fixture/user
package=$fixture/package
records=$fixture/records
tools=$fixture/tools
fixture_home=$user_tree/home
game_root=$user_tree/Game\ space\ é
app=$game_root/App
profile=$user_tree/Master\ slot\ 漢字
pack=$user_tree/Language\ pack\ é
state=$user_tree/state\ home\ é
cache=$user_tree/cache\ home\ 漢字
real_mkdir=$(command -v mkdir)
real_realpath=$(command -v realpath)
mkdir -p -- "$app" "$profile" "$pack" "$fixture_home" "$package/bin" "$package/data" "$records" "$tools"
printf 'owned inert data fixture\n' > "$app/ago.exe"
printf 'preserve profile\n' > "$profile/marker.txt"
printf 'owned config fixture\n' > "$package/data/runtime.cfg"
cp -- "$launcher" "$package/fgo-play.sh"
cat > "$package/bin/fgo-arcade-portable" <<'RUNNER'
#!/bin/sh
set -eu
printf '%s\n' "$#" "$@" > "$FGO_MOCK_RECORD/argv.txt"
for key in FGO_WORK_ROOT FGO_OUTPUT_ROOT FGO_SHADER_CACHE FGO_RENDER_MODE FGO_PORTABLE_PROFILE_DIR FGO_PORTABLE_PLAY FGO_PORTABLE_LOCAL_SUMMON FGO_BOOT_FRAMES FGO_BOOT_STARTUP_PASSES FGO_BOOT_UNWIND_SELFTEST FGO_PORTABLE_OWNED_CLICK FGO_PORTABLE_OWNED_TERMS FGO_PORTABLE_OWNED_RETURNING FGO_PORTABLE_OWNED_BATTLE FGO_PORTABLE_MASTER_SEED FGO_LANGUAGE FGO_LANGUAGE_PACK; do
    eval 'value=${'"$key"'-}'
    printf '%s=%s\n' "$key" "$value"
done > "$FGO_MOCK_RECORD/environment.txt"
printf 'owned dummy runner stdout\n'
printf 'owned dummy runner stderr\n' >&2
exit "${FGO_MOCK_EXIT:-0}"
RUNNER
cp -- "$package/bin/fgo-arcade-portable" "$package/bin/fgo-profiles"
cat > "$package/check-vulkan-features.sh" <<'PROBE'
#!/bin/sh
printf 'owned mock capability probe; no hardware accessed\n'
PROBE
cat > "$tools/flock" <<'FLOCK'
#!/bin/sh
[ "$#" = 2 ] && [ "$1" = -n ] && [ "$2" = 9 ] || exit 91
[ "${FGO_MOCK_FLOCK_BUSY:-0}" = 0 ]
FLOCK
cat > "$tools/uname" <<'UNAME'
#!/bin/sh
case "$1" in -s) printf '%s\n' "${FGO_MOCK_KERNEL:-Linux}" ;; -m) printf '%s\n' "${FGO_MOCK_ARCH:-x86_64}" ;; *) exit 92 ;; esac
UNAME
cat > "$tools/ldd" <<'LDD'
#!/bin/sh
printf 'owned mock dependency inspection: available\n'
LDD
cat > "$tools/vulkaninfo" <<'VULKAN'
#!/bin/sh
printf 'owned mock vulkaninfo\n'
VULKAN
cat > "$tools/mkdir" <<'MKDIR'
#!/bin/sh
# A broken launcher must never make the root-output regression test write outside this owned fixture.
for argument do
    case "$argument" in -p|--|"$FGO_MOCK_FIXTURE"|"$FGO_MOCK_FIXTURE"/*) ;;
    *) printf 'fixture guard refused mkdir outside scratch: %s\n' "$argument" >&2; exit 93 ;;
    esac
done
exec "$FGO_MOCK_REAL_MKDIR" "$@"
MKDIR
cat > "$tools/realpath" <<'REALPATH'
#!/bin/sh
# Git Bash can copy a directory for ln -s. In that case exercise the launcher's canonical-path rejection with an
# explicit alias fixture; native Linux resolves the real symlink with coreutils, without this fallback.
if [ -n "${FGO_MOCK_ALIAS:-}" ]; then
    for argument do case "$argument" in -*) ;; *) input=$argument ;; esac; done
    case "${input:-}" in "$FGO_MOCK_ALIAS"/*) printf '%s%s\n' "$FGO_MOCK_ALIAS_TARGET" "${input#"$FGO_MOCK_ALIAS"}"; exit 0 ;; esac
fi
exec "$FGO_MOCK_REAL_REALPATH" "$@"
REALPATH
chmod +x "$package/bin/fgo-arcade-portable" "$package/bin/fgo-profiles" "$package/check-vulkan-features.sh" "$tools/"*
export PATH="$tools:$PATH" FGO_MOCK_FIXTURE="$fixture" FGO_MOCK_REAL_MKDIR="$real_mkdir" FGO_MOCK_REAL_REALPATH="$real_realpath"
unset FGO_MOCK_ALIAS FGO_MOCK_ALIAS_TARGET
export XDG_STATE_HOME="$state" XDG_CACHE_HOME="$cache" FGO_OUTPUT_ROOT= FGO_SHADER_CACHE=
export FGO_PORTABLE_PROFILE_DIR="$profile" FGO_PORTABLE_OWNED_CLICK=stale FGO_PORTABLE_OWNED_TERMS=stale
export FGO_PORTABLE_OWNED_RETURNING=stale FGO_PORTABLE_OWNED_BATTLE=stale FGO_PORTABLE_MASTER_SEED=stale
unset FGO_LANGUAGE FGO_LANGUAGE_PACK FGO_RENDER_MODE
fail() { printf 'launcher fixture FAILED: %s\nartifacts: %s\n' "$*" "$fixture" >&2; exit 1; }
equal() { [ "$1" = "$2" ] || fail "$3: expected [$1], got [$2]"; }
arg() { sed -n "$(( $2 + 1 ))p" "$records/$1/argv.txt"; }
value() { sed -n "s/^$2=//p" "$records/$1/environment.txt"; }
invoke() {
    tag=$1; expected=$2; shift 2
    "$real_mkdir" -p -- "$records/$tag"
    code=0
    env HOME="$fixture_home" FGO_MOCK_RECORD="$records/$tag" sh "$package/fgo-play.sh" "$@" > "$records/$tag/stdout.txt" 2> "$records/$tag/stderr.txt" || code=$?
    equal "$expected" "$code" "$tag exit status"
}
snapshot() {
    find "$user_tree" "$package" -print | LC_ALL=C sort
    find "$user_tree" "$package" -type f -exec cksum {} + | LC_ALL=C sort
}
reject_unchanged() {
    rejected_tag=$1; shift
    snapshot > "$records/$rejected_tag.before"
    invoke "$rejected_tag" 2 "$@"
    snapshot > "$records/$rejected_tag.after"
    cmp -s "$records/$rejected_tag.before" "$records/$rejected_tag.after" || fail "$rejected_tag mutated user data before rejecting arguments"
    [ ! -e "$records/$rejected_tag/argv.txt" ] || fail "$rejected_tag ran the dummy runner"
}
check_launch() {
    launch_tag=$1; launch_out=$2
    equal 5 "$(sed -n '1p' "$records/$launch_tag/argv.txt")" "$launch_tag argument count"
    equal portable "$(arg "$launch_tag" 1)" "$launch_tag profile mode"
    equal vulkan "$(arg "$launch_tag" 2)" "$launch_tag renderer"
    equal "$app/ago.exe" "$(arg "$launch_tag" 3)" "$launch_tag absolute executable path"
    equal "$package/data" "$(arg "$launch_tag" 4)" "$launch_tag absolute runtime data path"
    equal "$launch_out" "$(arg "$launch_tag" 5)" "$launch_tag absolute output path"
    equal "$game_root" "$(value "$launch_tag" FGO_WORK_ROOT)" "$launch_tag work root"
    equal 0 "$(cat "$launch_out/exit-status.txt")" "$launch_tag persisted exit status"
    for directory in state cache log; do [ -d "$launch_out/$directory" ] || fail "$launch_tag missing $directory"; done
}

default_output=$state/fgo-arcade-portable
for form in root app executable; do
    case "$form" in root) input=$game_root ;; app) input=$app ;; executable) input=$app/ago.exe ;; esac
    invoke "$form" 0 --game "$input" --session "$form"
    check_launch "$form" "$default_output/build/boot-p2/portable-play-$form"
    equal "$default_output" "$(value "$form" FGO_OUTPUT_ROOT)" "$form XDG state root"
    equal "$cache/fgo-arcade-portable/shaders" "$(value "$form" FGO_SHADER_CACHE)" "$form XDG cache root"
    for key in FGO_PORTABLE_PROFILE_DIR FGO_PORTABLE_OWNED_CLICK FGO_PORTABLE_OWNED_TERMS FGO_PORTABLE_OWNED_RETURNING FGO_PORTABLE_OWNED_BATTLE FGO_PORTABLE_MASTER_SEED; do
        equal '' "$(value "$form" "$key")" "$form clears inherited $key"
    done
    equal 1 "$(value "$form" FGO_PORTABLE_PLAY)" "$form play mode"
    equal 0 "$(value "$form" FGO_BOOT_FRAMES)" "$form unbounded interactive frames"
    equal auto "$(value "$form" FGO_RENDER_MODE)" "$form automatic display mode default"
done
for render_mode in auto hdtv720 hdtv1080 wqhd; do
    (
        export FGO_RENDER_MODE="$render_mode"
        invoke "render_$render_mode" 0 --game "$app" --session "render_$render_mode"
        equal "$render_mode" "$(value "render_$render_mode" FGO_RENDER_MODE)" 'explicit render mode is preserved'
    )
done
(
    export FGO_RENDER_MODE=
    invoke render_empty 0 --game "$app" --session render_empty
    equal auto "$(value render_empty FGO_RENDER_MODE)" 'empty render mode uses automatic selection'
)
invoke unique_a 0 --game "$app"
invoke unique_b 0 --game "$app"
unique_a=$(arg unique_a 5); unique_b=$(arg unique_b 5)
[ "$unique_a" != "$unique_b" ] && [ -d "$unique_a" ] && [ -d "$unique_b" ] || fail 'unnamed sessions collided'
printf 'preserve named session\n' > "$default_output/build/boot-p2/portable-play-root/marker.txt"
reject_unchanged repeated_session --game "$app" --session root
(
    export FGO_OUTPUT_ROOT="$user_tree/env output" FGO_SHADER_CACHE="$user_tree/explicit cache é"
    explicit=$user_tree/explicit\ output\ 漢字
    invoke explicit 0 --game "$app/ago.exe" --session explicit --output-root "$explicit" --profile "$profile" --auto-register --english --pack "$pack"
    check_launch explicit "$explicit/build/boot-p2/portable-play-explicit"
    equal "$explicit" "$(value explicit FGO_OUTPUT_ROOT)" 'explicit output overrides environment'
    [ ! -e "$FGO_OUTPUT_ROOT" ] || fail 'unused environment output root was created'
    equal "$FGO_SHADER_CACHE" "$(value explicit FGO_SHADER_CACHE)" 'explicit shader cache'
    equal "$profile" "$(value explicit FGO_PORTABLE_PROFILE_DIR)" 'explicit profile path'
    equal en "$(value explicit FGO_LANGUAGE)" 'English mode'
    equal "$pack" "$(value explicit FGO_LANGUAGE_PACK)" 'explicit language pack'
    equal 1 "$(value explicit FGO_PORTABLE_OWNED_CLICK)" 'requested registration click'
    equal 1 "$(value explicit FGO_PORTABLE_OWNED_TERMS)" 'requested registration terms'
    equal '' "$(value explicit FGO_PORTABLE_OWNED_RETURNING)" 'no inherited returning-player automation'
)
(
    export FGO_OUTPUT_ROOT="$user_tree/environment output é"
    invoke environment_output 0 --game "$app" --session environment
    check_launch environment_output "$FGO_OUTPUT_ROOT/build/boot-p2/portable-play-environment"
    equal "$FGO_OUTPUT_ROOT" "$(value environment_output FGO_OUTPUT_ROOT)" 'environment output root'
)
(
    unset XDG_STATE_HOME XDG_CACHE_HOME
    invoke home_fallback 0 --game "$app" --session home
    check_launch home_fallback "$fixture_home/.local/state/fgo-arcade-portable/build/boot-p2/portable-play-home"
    equal "$fixture_home/.cache/fgo-arcade-portable/shaders" "$(value home_fallback FGO_SHADER_CACHE)" 'HOME cache fallback'
)
(
    export FGO_MOCK_EXIT=37
    invoke failed_runner 37 --game "$app" --session failed
    equal 37 "$(cat "$default_output/build/boot-p2/portable-play-failed/exit-status.txt")" 'runner exit is persisted and propagated'
)
reject_unchanged missing_game
reject_unchanged unknown_option --unknown
reject_unchanged missing_value --game
reject_unchanged empty_value --game ''
reject_unchanged absent_game --game "$user_tree/absent"
reject_unchanged invalid_session --game "$app" --session '../escape'
reject_unchanged relative_output --game "$app" --output-root relative
(
    export XDG_STATE_HOME=relative-state
    reject_unchanged relative_xdg_state --game "$app"
)
reject_unchanged missing_profile --game "$app" --profile "$user_tree/no-profile"
reject_unchanged profile_in_game --game "$app" --profile "$app"
reject_unchanged missing_pack --game "$app" --english --pack "$user_tree/no-pack"
reject_unchanged ignored_pack --game "$app" --pack "$pack"
reject_unchanged output_equals_game --game "$app" --output-root "$app"
reject_unchanged output_in_game --game "$app" --output-root "$app/new-output"
reject_unchanged output_contains_game --game "$app" --output-root "$game_root"
reject_unchanged root_output --game "$app" --output-root /
ln -s -- "$app" "$user_tree/game-link"
if [ ! -L "$user_tree/game-link" ]; then
    export FGO_MOCK_ALIAS="$user_tree/game-link" FGO_MOCK_ALIAS_TARGET="$app"
    printf 'Host has no real symlink fixture; canonical alias cases use controlled realpath (no native symlink claim).\n'
fi
reject_unchanged symlink_output --game "$app" --output-root "$user_tree/game-link/new-output"
(
    export FGO_SHADER_CACHE="$app/new-cache"
    reject_unchanged cache_in_game --game "$app"
    export FGO_SHADER_CACHE="$user_tree/game-link/new-cache"
    reject_unchanged symlink_cache --game "$app"
    export FGO_SHADER_CACHE=relative-cache
    reject_unchanged relative_cache --game "$app"
)
(
    export FGO_MOCK_FLOCK_BUSY=1
    reject_unchanged busy_output --game "$app" --session busy
)
snapshot > "$records/preflight.before"
invoke preflight 0 --preflight --output-root "$user_tree/preflight-must-not-exist"
snapshot > "$records/preflight.after"
cmp -s "$records/preflight.before" "$records/preflight.after" || fail 'preflight mutated user data'
[ ! -e "$records/preflight/argv.txt" ] || fail 'preflight started the runner'
reject_unchanged preflight_session --preflight --game "$app"
(
    export FGO_MOCK_ARCH=aarch64
    reject_unchanged preflight_architecture --preflight
)
(
    export FGO_MOCK_KERNEL=OtherOS
    reject_unchanged preflight_kernel --preflight
)
equal 'preserve profile' "$(cat "$profile/marker.txt")" 'profile fixture is unchanged'
equal 'owned inert data fixture' "$(cat "$app/ago.exe")" 'game fixture is unchanged'
printf 'Launcher fixture contracts passed (controlled runner, dependencies and flock; no native Linux or hardware claim).\nArtifacts: %s\n' "$fixture"
