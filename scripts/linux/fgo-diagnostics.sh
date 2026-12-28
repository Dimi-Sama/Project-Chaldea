#!/bin/sh
# Privacy-limited diagnostics; default is a read-only manifest preview.
# Usage: fgo-diagnostics.sh [--run CHECK-DIR] [--session SESSION-DIR] [--output DIR] [--archive]
# No upload, installation, save/asset read, core dump, environment dump or recursive log collection.
set -eu
umask 077
PKG=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
run=; session=; output=; archive=0
die() { printf '%s\n' "$*" >&2; exit 2; }
while [ "$#" -gt 0 ]; do
    case "$1" in
    --run|--session|--output)
        [ "$#" -ge 2 ] && [ -n "$2" ] || die "$1 needs a directory"
        case "$1" in --run) run=$2 ;; --session) session=$2 ;; --output) output=$2 ;; esac; shift 2 ;;
    --archive) archive=1; shift ;;
    --dry-run) archive=0; shift ;;
    -h|--help) sed -n '2,4p' "$0"; exit 0 ;;
    *) die "unknown option: $1" ;;
    esac
done
if [ -n "$run" ]; then run=$(CDPATH= cd -- "$run" && pwd -P) || die '--run directory unavailable'; fi
if [ -n "$session" ]; then session=$(CDPATH= cd -- "$session" && pwd -P) || die '--session directory unavailable'; fi
manifest() {
    cat <<'EOF'
DIAGNOSTIC ALLOWLIST (local only; archive only with --archive)
system.txt: OS ID/version, kernel/architecture (no hostname), CPU model/topology, display GPU IDs.
vulkan.txt: bounded vulkaninfo summary/device features; no full report or environment.
dependencies.txt: owned runner ELF interpreter, needed library names and loader resolution status.
results.tsv: validated test names/status/numeric exit/duration only; no scratch paths or contents.
display.tsv: requested owned-window mode, classification, numeric exit/duration only; no output contents.
logs/*.txt: projections of fixed preflight/game/test stdout/stderr; known technical fields only,
including display mode choices, dimensions, density and window status (no display names or paths).
Final PORTABLE results retain numeric shutdown/destroy status and only closed known stop symbols.
exit-status.txt: numeric exit status; signal number inferred when exit >128, no core dump.
MANIFEST.txt: exact archive member list. summary.txt: scope and missing optional probes.
EXCLUDED: Master saves/profiles, scratch, screenshots, assets, boot_run.json, traces, config,
credentials, user/account names, full paths, hostnames, full home/environment/process dumps.
Raw local logs are retained at their source; unknown log text is deliberately omitted.
Each log projection reads at most 5 MiB / 10000 lines. Large raw logs are never archived.
EOF
}
manifest
[ "$archive" -eq 1 ] || exit 0
command -v tar >/dev/null 2>&1 || die 'tar is required to create a diagnostic archive'
base=${output:-${XDG_STATE_HOME:-${HOME:?HOME or XDG_STATE_HOME is required}/.local/state}/fgo-arcade-portable/diagnostics}
case "$base" in /*) ;; *) die '--output / XDG_STATE_HOME must be absolute' ;; esac
mkdir -p -- "$base"
base=$(CDPATH= cd -- "$base" && pwd -P)
OUT=$(mktemp -d "$base/fgo-diagnostics-$(date -u +%Y%m%dT%H%M%SZ)-XXXXXX")
mkdir -- "$OUT/logs"
manifest > "$OUT/summary.txt"
# Only regular direct files (and validated known subdirectories below --run) are read.
regular() { [ -f "$1" ] && [ ! -L "$1" ]; }
# Runtime diagnostics have deliberately closed vocabularies; all path/identity text is dropped.
project_log() {
    head -c 5242880 -- "$1" | LC_ALL=C awk '
    function unsigned_normal(value) {sub(/^0+/,"",value);return value==""?"0":value}
    function unsigned_le(left,right, l,r) {
        l=unsigned_normal(left);r=unsigned_normal(right)
        # Prefixes force a string comparison: awk numbers cannot represent every uint64_t exactly.
        return length(l)<length(r) || (length(l)==length(r) && ("x" l)<=("x" r))
    }
    NR>10000 {exit}
    /^\[fgo\.display\] / {
        known_stage=0
        for(i=2;i<=NF;i++) if($i ~ /^stage=(mode|created|placed|activated|boot|swapchain)$/) known_stage=1
        if(!known_stage) next
        printf "[fgo.display]"
        for(i=2;i<=NF;i++) {
            if($i ~ /^stage=(mode|created|placed|activated|boot|swapchain)$/) printf " %s",$i
            else if($i ~ /^requested=(auto|hdtv720|hdtv1080|wqhd)$/) printf " %s",$i
            else if($i ~ /^selected=(hdtv720|hdtv1080|wqhd)$/) printf " %s",$i
            else if($i ~ /^source=(auto|explicit|default|fallback)$/) printf " %s",$i
            else if($i ~ /^driver=(x11|wayland|windows|other)$/) printf " %s",$i
            else if($i ~ /^(display_pixels|render|logical|pixels|drawable)=[0-9]+x[0-9]+$/) printf " %s",$i
            else if($i ~ /^density=[0-9]+(\.[0-9]+)?$/) printf " %s",$i
            else if($i ~ /^(probe_status|status|surface_status|backend|fullscreen|scaled|presentable|windowed)=-?[0-9]+$/) printf " %s",$i
        }
        print ""; next
    }
    /^portable\.(startup|host_io) / {
        printf "%s", $1
        for(i=2;i<=NF;i++) {
            if($i ~ /^(status|native_error|exists|readable|writable|before_guest|exit_code|signal)=-?[0-9]+$/) printf " %s",$i
            else if($i ~ /^stage=(runtime-config|runtime-create|runtime-start|boot-display|file-provider|guest-create|cabinet-store|profile-open|guest-enter|save-read|save-replace|directory-create|directory-check|profile-create|profile-lock)$/) printf " %s",$i
            else if($i ~ /^operation=(lstat|mkdir|open-temp|write-temp|fsync-temp|close-temp|rename-save|open-directory|fsync-directory|read-save|stat|open|read|write|rename|unlink|close|flock|none|realpath|require-directory|refuse-link|require-file|parent|read-capacity|allocate-read|open-profile-lock|fstat-profile-lock|require-lock-file|flock-profile-lock|opendir-profiles)$/) printf " %s",$i
        }
        print " path=<redacted>"; next
    }
    /^portable\.sync / {
        query_count=region_count=offset_count=0;query_valid=region_valid=offset_valid=0
        for(i=2;i<=NF;i++) {
            if($i ~ /^query_bytes=/) {query_count++;query_valid=($i ~ /^query_bytes=[0-9]+$/);query=substr($i,index($i,"=")+1)}
            else if($i ~ /^region_bytes=/) {region_count++;region_valid=($i ~ /^region_bytes=[0-9]+$/);region=substr($i,index($i,"=")+1)}
            else if($i ~ /^object_offset=/) {offset_count++;offset_valid=($i ~ /^object_offset=[0-9]+$/);offset=substr($i,index($i,"=")+1)}
        }
        offset_safe=query_count==1 && region_count==1 && offset_count==1 && query_valid && region_valid && offset_valid && unsigned_normal(query)!="0" && unsigned_le(offset,region)
        printf "portable.sync"
        for(i=2;i<=NF;i++) {
            if($i ~ /^operation=_(Mtx|Cnd)_(init|destroy)_in_situ$/) printf " %s",$i
            else if($i ~ /^reason=(null-object|query-failed|not-committed|not-writable|outside-region|short-region|unknown-object|already-in-situ|already-dynamic|native-export-unavailable)$/) printf " %s",$i
            else if($i ~ /^kernel_query=(found|missing|unavailable)$/) printf " %s",$i
            else if($i ~ /^kernel_(readable|writable|executable)=(0|1)$/) printf " %s",$i
            else if($i ~ /^object_offset=[0-9]+$/) {if(offset_safe)printf " %s",$i}
            else if($i ~ /^(bytes|type|owned_runtime|owned_primitives|query_bytes|state|protect|region_bytes|native_error|kernel_remaining_bytes)=[0-9]+$/) printf " %s",$i
        }
        print "";next
    }
    /^portable\.scheduler / {
        for(key in scheduler_seen)delete scheduler_seen[key]
        printf "portable.scheduler"
        for(i=2;i<=NF;i++) {
            token=$i;key=token;sub(/=.*/,"",key)
            # Free-form tails can contain text that resembles a valid field. Stop before any such tail.
            if(scheduler_seen[key]++)break
            if(token ~ /^operation=set-priority$/ || token ~ /^backend=(posix|sdl)$/ ||
               token ~ /^(requested|requested_nice|applied_nice)=-?[0-9]+$/ ||
               token ~ /^(result|restored)=(0|1)$/ ||
               token ~ /^(native_error|posix_error|restore_error)=[0-9]+$/)printf " %s",token
            else break
        }
        print "";next
    }
    /^\[0\] Vulkan float32 atomic add: queried buffer=(yes|no) shared=(yes|no); enabled buffer=(yes|no) shared=(yes|no); buffer CAS emulation=(yes|no)$/ {
        # Accept the entire fixed backend message only; never retain a free-form tail.
        printf "portable.vulkan queried_buffer=%d queried_shared=%d enabled_buffer=%d enabled_shared=%d buffer_cas=%d\n", ($7=="buffer=yes"), ($8=="shared=yes;"), ($10=="buffer=yes"), ($11=="shared=yes;"), ($14=="emulation=yes")
        next
    }
    /whole BOOT|PORTABLE session ended/ {
        # fgo-play repeats these fixed stdout messages with exactly two leading spaces.
        summary=$0;sub(/^  /,"",summary)
        if(summary ~ /^whole BOOT mode=portable status=[0-9]+ masks=[0-9]+\/[0-9]+ entries=[0-9]+ stop=(C17\.worker-join-timeout|MSVCP140\.dll!_Mtx_init_in_situ)?; guest shutdown=[0-9]+ runtime destroy=[0-9]+$/) {
            split(summary,fields," ");split(substr(fields[5],7),masks,"/")
            symbol=fields[7];sub(/^stop=/,"",symbol);sub(/;$/,"",symbol)
            if(symbol=="")symbol="none"
            printf "portable.result mode=portable %s real_milestones=%s diagnostic_milestones=%s %s stop=%s guest_%s runtime_%s\n",fields[4],masks[1],masks[2],fields[6],symbol,fields[9],fields[11]
        } else if(summary ~ /^PORTABLE session ended normally: the game called exit\(0\), [0-9]+ of [0-9]+ exit functions completed, runtime released$/) {
            split(summary,fields," ")
            # The producer emits this line only when every registered exit function completed.
            if(("x" unsigned_normal(fields[9]))==("x" unsigned_normal(fields[11])))
                printf "portable.termination normal=1 guest_exit=0 exit_completed=%s exit_registered=%s runtime_released=1\n",fields[9],fields[11]
        }
        # Malformed prefixes/tails cannot fall through to generic signal/error projections.
        next
    }
    /^renderer=vulkan$/ {print;next}
    /^(audio_output|profile_store|host_save) check [0-9]+ line [0-9]+:/ {print $1 " check=" $3 " source_line=" ($5+0);next}
    /^(worker host|thread primitives|boot display|display mode|startup contract) line [0-9]+:/ {print $1 "_" $2 " source_line=" ($4+0);next}
    /^owned Vulkan boot display PASS: (hdtv720|hdtv1080|wqhd) render [0-9]+x[0-9]+;/ {size=$8;if(size !~ /^[0-9]+x[0-9]+;$/)next;sub(/;$/,"",size);print "owned_display mode=" $6 " render=" size " result=passed";next}
    /^timed wait status=[0-9]+ native=-?[0-9]+ attempts=[0-9]+$/ {print;next}
    /^guest_crt: [0-9]+ cases, [0-9]+ mismatch\(es\)/ {print "guest_crt cases=" $2 " mismatches=" $4;next}
    /error while loading shared libraries:/ {
        for(i=1;i<=NF;i++) if($i ~ /^[A-Za-z0-9_.+-]+\.so(\.[0-9]+)*:$/) {gsub(/:$/,"",$i);print "missing_library=" $i}
        next
    }
    /^FGO_TEST_HARDWARE_UNAVAILABLE([ :]|$)/ {print "hardware_unavailable=1";next}
    /^FGO_TEST_SKIPPED([ :]|$)/ {print "required_case_not_exercised=1";next}
    /[Ss]egmentation fault/ {print "signal=11";next}
    /[Aa]borted/ {print "signal=6";next}
    /^RESULT:/ { if($0 ~ /every required feature is present/) print "vulkan_required_features=present"; else if($0 ~ /required feature.*missing/) print "vulkan_required_features=missing"; next }
    /^[[:space:]]*(ok|MISSING|absent)[[:space:]]+/ {
        if($2 ~ /^[A-Za-z0-9_]+$/) print $1 " " $2; next
    }
    /^vulkaninfo not found/ {print "missing_dependency=vulkaninfo";next}
    ' > "$2"
}
copy_log() { if regular "$1"; then project_log "$1" "$OUT/logs/$2"; fi; }
{
    printf 'kernel='; uname -srm
    if regular /etc/os-release; then
        awk -F= '$1 ~ /^(NAME|ID|VERSION_ID)$/ {v=substr($0,index($0,"=")+1);gsub(/[^A-Za-z0-9 ._()+-]/,"",v);print $1 "=" v}' /etc/os-release
    else printf '%s\n' 'os_release=unavailable'; fi
    if command -v lscpu >/dev/null 2>&1; then
        LC_ALL=C lscpu 2>/dev/null | awk -F: '$1 ~ /^(Architecture|CPU\(s\)|Vendor ID|Model name|Thread\(s\) per core|Core\(s\) per socket|Socket\(s\))$/ {print}'
    else printf '%s\n' 'cpu_probe=unavailable'; fi
    if command -v lspci >/dev/null 2>&1; then
        LC_ALL=C lspci -nn 2>/dev/null | awk '/VGA compatible controller:|3D controller:|Display controller:/ {gsub(/[^A-Za-z0-9 .,:_()\[\]+\/-]/,"");print}'
    else printf '%s\n' 'gpu_pci_probe=unavailable'; fi
} > "$OUT/system.txt"
{
    if command -v vulkaninfo >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
        # vulkaninfo may hang in a broken driver; its raw output is never persisted.
        set +e
        probe=$(timeout --kill-after=5 30 vulkaninfo --summary 2>/dev/null); code=$?
        set -e
        printf 'vulkaninfo_exit=%s\n' "$code"
        printf '%s\n' "$probe" | awk -F= '/^[[:space:]]*(apiVersion|driverVersion|vendorID|deviceID|deviceType|deviceName|driverID|driverName|driverInfo)[[:space:]]*=/ {gsub(/[^A-Za-z0-9 ._()=:+-]/,"");print}'
        if [ -f "$PKG/check-vulkan-features.sh" ]; then
            set +e
            probe=$(timeout --kill-after=5 30 sh "$PKG/check-vulkan-features.sh" 2>/dev/null); code=$?
            set -e
            printf 'feature_check_exit=%s\n' "$code"
            printf '%s\n' "$probe" | awk '/^[[:space:]]*(ok|MISSING|absent)[[:space:]]+/ && $2 ~ /^[A-Za-z0-9_]+$/ {print $1 " " $2} /^RESULT:/ {if(/every required feature is present/)print "required_features=present";else if(/missing/)print "required_features=missing"}'
        fi
    else printf '%s\n' 'vulkan_probe=unavailable (vulkaninfo or timeout missing; no installation attempted)'; fi
} > "$OUT/vulkan.txt"
{
    if regular "$PKG/bin/fgo-arcade-portable" && command -v readelf >/dev/null 2>&1; then
        LC_ALL=C readelf -d "$PKG/bin/fgo-arcade-portable" 2>/dev/null | awk '/\(NEEDED\)/ {s=$0;sub(/^.*\[/,"",s);sub(/\].*$/,"",s);if(s ~ /^[A-Za-z0-9_.+-]+$/)print "needed=" s}'
        LC_ALL=C readelf -l "$PKG/bin/fgo-arcade-portable" 2>/dev/null | awk '/Requesting program interpreter:/ {s=$0;sub(/^.*\//,"",s);sub(/\].*$/,"",s);if(s ~ /^[A-Za-z0-9_.+-]+$/)print "interpreter=" s}'
    else printf '%s\n' 'elf_metadata=unavailable'; fi
    if regular "$PKG/bin/fgo-arcade-portable" && command -v ldd >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
        set +e
        deps=$(LC_ALL=C timeout --kill-after=5 10 ldd "$PKG/bin/fgo-arcade-portable" 2>/dev/null); code=$?
        set -e
        printf 'ldd_exit=%s\n' "$code"
        printf '%s\n' "$deps" | awk '$1 ~ /^[A-Za-z0-9_.+-]+\.so(\.[0-9]+)*$/ {print $1 " " ($0 ~ /not found/ ? "missing" : "resolved")}'
    else printf '%s\n' 'loader_resolution=unavailable'; fi
} > "$OUT/dependencies.txt"
if [ -n "$run" ]; then
    for stem in preflight selftest game; do
        copy_log "$run/$stem.stdout.txt" "$stem.stdout.txt"
        copy_log "$run/$stem.stderr.txt" "$stem.stderr.txt"
    done
    if [ -d "$run/selftest" ] && [ ! -L "$run/selftest" ]; then
        if regular "$run/selftest/results.tsv"; then
            awk -F '\t' 'BEGIN{OFS="\t";print "test","status","exit_code","duration_seconds"}
            $1 ~ /^(arcade_service|cabinet_service|credit_configuration|title_service|local_profile|local_master|local_summon|local_issue|local_sortie|local_quest|local_event|language_pack|local_play|digital_deck|cpu_topology|profile_store|host_save|device_service|network_state|virtual_lan|free_play|audio_output|audio_output_dummy_device|audio_output_unavailable_device|portable_bootstrap|game_input|boot_worker_host|boot_thread_primitives|boot_atomic_memory|lift_atomic_native|vk_glsl_contract|guest_crt|display_mode|startup_contract|win32_memory)_tests$/ && $2 ~ /^(passed|failed|timeout|missing_dependency|missing_test|hardware_unavailable|unsupported_binary|signal_failure|not_exercised|invocation_error)$/ && $3 ~ /^[0-9]+$/ && $4 ~ /^[0-9]+$/ {print $1,$2,$3,$4}' "$run/selftest/results.tsv" > "$OUT/results.tsv"
        fi
        if [ -d "$run/selftest/tests" ] && [ ! -L "$run/selftest/tests" ]; then
            for dir in "$run/selftest/tests/"*_tests-*; do
                [ -d "$dir" ] && [ ! -L "$dir" ] || continue
                name=${dir##*/}
                name=${name%-*}
                case "$name" in
                arcade_service_tests|cabinet_service_tests|credit_configuration_tests|title_service_tests|local_profile_tests|local_master_tests|local_summon_tests|local_issue_tests|local_sortie_tests|local_quest_tests|local_event_tests|language_pack_tests|local_play_tests|digital_deck_tests|cpu_topology_tests|profile_store_tests|host_save_tests|device_service_tests|network_state_tests|virtual_lan_tests|free_play_tests|audio_output_tests|audio_output_dummy_device_tests|audio_output_unavailable_device_tests|portable_bootstrap_tests|game_input_tests|boot_worker_host_tests|boot_thread_primitives_tests|boot_atomic_memory_tests|lift_atomic_native_tests|vk_glsl_contract_tests|guest_crt_tests|display_mode_tests|startup_contract_tests|win32_memory_tests) ;;
                *) continue ;;
                esac
                copy_log "$dir/stdout.txt" "$name.stdout.txt"
                copy_log "$dir/stderr.txt" "$name.stderr.txt"
            done
        fi
    fi
    if regular "$run/display.tsv"; then
        awk -F '\t' 'BEGIN{OFS="\t";print "mode","status","exit_code","duration_seconds"}
        $1 ~ /^(hdtv720|hdtv1080|wqhd)$/ && $2 ~ /^(passed|failed|hardware_unavailable|timeout|missing_test|missing_dependency|unsupported_binary|invocation_error|signal_failure|not_exercised)$/ && $3 ~ /^[0-9]+$/ && $4 ~ /^[0-9]+$/ {print $1,$2,$3,$4}' "$run/display.tsv" > "$OUT/display.tsv"
    fi
    if [ -d "$run/display" ] && [ ! -L "$run/display" ]; then
        for dir in "$run/display/"*-*; do
            [ -d "$dir" ] && [ ! -L "$dir" ] || continue
            name=${dir##*/}; name=${name%-*}
            case "$name" in hdtv720|hdtv1080|wqhd) ;; *) continue ;; esac
            copy_log "$dir/stdout.txt" "display-$name.stdout.txt"
            copy_log "$dir/stderr.txt" "display-$name.stderr.txt"
        done
    fi
    if regular "$run/exit-status.txt"; then
        awk '/^[0-9]+$/ {print "exit_code=" $0; if($0>128 && $0<256)print "possible_signal=" ($0-128);exit}' "$run/exit-status.txt" > "$OUT/exit-status.txt"
    fi
    if regular "$run/check.tsv"; then
        awk -F '\t' 'BEGIN{OFS="\t"}
        NR==1 {format=NF;if(format==6)print "preflight_exit","selftest_exit","display","display_exit","game","exit_code";else if(format==4)print "preflight_exit","selftest_exit","game","exit_code";next}
        NR==2 && format==4 && $1 ~ /^[0-9]+$/ && $2 ~ /^[0-9]+$/ && $3 ~ /^(not_requested|requested|blocked_by_checks)$/ && $4 ~ /^[0-9]+$/ {print $1,$2,$3,$4}
        NR==2 && format==6 && $1 ~ /^[0-9]+$/ && $2 ~ /^[0-9]+$/ && $3 ~ /^(not_requested|requested)$/ && $4 ~ /^[0-9]+$/ && $5 ~ /^(not_requested|requested|blocked_by_checks)$/ && $6 ~ /^[0-9]+$/ {print $1,$2,$3,$4,$5,$6}' "$run/check.tsv" > "$OUT/check.tsv"
    fi
fi
if [ -n "$session" ]; then
    copy_log "$session/stdout.txt" session.stdout.txt
    copy_log "$session/stderr.txt" session.stderr.txt
    if regular "$session/exit-status.txt"; then awk '/^[0-9]+$/ {print "exit_code=" $0;exit}' "$session/exit-status.txt" > "$OUT/session-exit-status.txt"; fi
fi
(CDPATH= cd -- "$OUT" && find . -type f ! -name MANIFEST.txt | LC_ALL=C sort) > "$OUT/MANIFEST.txt"
name=${OUT##*/}
# GNU tar numeric ownership prevents local account names/IDs entering headers.
tar --owner=0 --group=0 --numeric-owner -czf "$OUT.tar.gz" -C "$base" "$name"
if command -v sha256sum >/dev/null 2>&1; then (CDPATH= cd -- "$base" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256"); fi
printf '\nDiagnostic archive: %s.tar.gz\n' "$OUT"
printf '%s\n' 'Review MANIFEST.txt and the projected logs before sharing. Nothing was uploaded.'
