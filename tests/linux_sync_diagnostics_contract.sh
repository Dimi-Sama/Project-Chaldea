#!/bin/sh
# Targeted collector privacy fixtures only: no runtime, game, GPU, Linux-host or SSH execution.
set -eu
umask 077
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
mkdir -p "$ROOT/build/linux-script-fixtures"
OUT=$(mktemp -d "$ROOT/build/linux-script-fixtures/sync-diagnostics-XXXXXX")
mkdir -p "$OUT/package" "$OUT/session" "$OUT/run" "$OUT/tools"
cp "$ROOT/scripts/linux/fgo-diagnostics.sh" "$OUT/package/"
# Optional probes are controlled fixtures; this test concerns only the log projection.
printf '#!/bin/sh\nexit 2\n' > "$OUT/tools/vulkaninfo"
printf '#!/bin/sh\nexit 0\n' > "$OUT/tools/lscpu"
cp "$OUT/tools/lscpu" "$OUT/tools/lspci"
chmod +x "$OUT/tools/"*
export PATH="$OUT/tools:$PATH"
: > "$OUT/session/stderr.txt"
: > "$OUT/expected.txt"
numeric='object_offset=64 bytes=80 type=2 owned_runtime=1 owned_primitives=1 query_bytes=48 state=4096 protect=4 region_bytes=4096 native_error=22 kernel_query=found kernel_readable=1 kernel_writable=1 kernel_executable=0 kernel_remaining_bytes=4032'
for operation in _Mtx_init_in_situ _Mtx_destroy_in_situ _Cnd_init_in_situ _Cnd_destroy_in_situ; do
    for reason in null-object query-failed not-committed not-writable outside-region short-region unknown-object already-in-situ already-dynamic native-export-unavailable; do
        printf 'portable.sync operation=%s reason=%s %s object=0x1111222233334444 region=0x5555666677778888 allocation=0x9999aaaabbbbcccc region_base=5555666677778888 allocation_base=9999aaaabbbbcccc object_address=4886718345 region_address=4886718346 allocation_address=4886718347 path="/home/sync-private-owner/secret-sync-value" account=sync-private-owner unknown=secret-sync-value\n' "$operation" "$reason" "$numeric" >> "$OUT/session/stderr.txt"
        printf 'portable.sync operation=%s reason=%s %s\n' "$operation" "$reason" "$numeric" >> "$OUT/expected.txt"
    done
done
cat >> "$OUT/session/stderr.txt" <<'EOF'
portable.sync operation=_Mtx_init reason=secret-sync-value object_offset=-1 bytes=0x50 type=2.0 owned_runtime=1e2 owned_primitives=1;secret-sync-value query_bytes=48suffix state=0x1000 protect=-4 region_bytes=/home/sync-private-owner native_error=22;secret-sync-value object=0x123456789abcdef0 region=4886718348 allocation=4886718349 path="/home/sync-private-owner"
portable.sync operation=_Mtx_init_in_situ;secret-sync-value reason=query-failed;secret-sync-value object_offset=64;secret-sync-value bytes=80;secret-sync-value unknown=secret-sync-value
EOF
printf 'portable.sync\nportable.sync\n' >> "$OUT/expected.txt"
cat >> "$OUT/session/stderr.txt" <<'EOF'
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 bytes=80 query_bytes=0 state=0 protect=0 region_bytes=0 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 bytes=80 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 bytes=80 query_bytes=0x30 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 bytes=80 query_bytes=000 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region object_offset=4886718345 bytes=80 query_bytes=48 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region object_offset=64 bytes=80 query_bytes=48 region_bytes=0x1000 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region object_offset=9007199254740993 query_bytes=48 region_bytes=9007199254740992
portable.sync operation=_Mtx_init_in_situ reason=not-writable object_offset=9007199254740992 query_bytes=48 region_bytes=9007199254740992
portable.sync operation=_Mtx_init_in_situ reason=not-writable object_offset=000064 query_bytes=000048 region_bytes=00004096
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 query_bytes=0 query_bytes=48 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=not-writable object_offset=64 query_bytes=48 region_bytes=4096 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=outside-region object_offset=64 object_offset=4886718345 query_bytes=48 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 bytes=80 query_bytes=48 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed object_offset=4886718345 query_bytes=0 region_bytes=0 kernel_query=found kernel_readable=1 kernel_writable=1 kernel_executable=0 kernel_remaining_bytes=4096 kernel_region_base=0x5555666677778888 kernel_path="/home/sync-private-owner/secret-sync-value"
portable.sync operation=_Cnd_init_in_situ reason=not-committed object_offset=64 query_bytes=48 region_bytes=4096 kernel_query=missing kernel_readable=0 kernel_writable=0 kernel_executable=0 kernel_remaining_bytes=0
portable.sync operation=_Mtx_destroy_in_situ reason=unknown-object kernel_query=unavailable kernel_readable=0 kernel_writable=0 kernel_executable=0 kernel_remaining_bytes=0000
portable.sync operation=_Cnd_destroy_in_situ reason=unknown-object kernel_query=secret-sync-value kernel_readable=2 kernel_writable=01 kernel_executable=-1 kernel_remaining_bytes=0x1000
portable.sync operation=_Mtx_init_in_situ reason=unknown-object kernel_query=found;secret-sync-value kernel_readable=1;secret-sync-value kernel_writable=1.0 kernel_executable=1e0 kernel_remaining_bytes=4096;secret-sync-value
portable.sync operation=_Cnd_init_in_situ reason=not-writable kernel_query=found kernel_readable=1 kernel_writable=0 kernel_executable=1 kernel_remaining_bytes=9007199254740993
EOF
cat >> "$OUT/expected.txt" <<'EOF'
portable.sync operation=_Mtx_init_in_situ reason=query-failed bytes=80 query_bytes=0 state=0 protect=0 region_bytes=0 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed bytes=80 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed bytes=80 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed bytes=80 query_bytes=000 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region bytes=80 query_bytes=48 region_bytes=4096 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region bytes=80 query_bytes=48 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=outside-region query_bytes=48 region_bytes=9007199254740992
portable.sync operation=_Mtx_init_in_situ reason=not-writable object_offset=9007199254740992 query_bytes=48 region_bytes=9007199254740992
portable.sync operation=_Mtx_init_in_situ reason=not-writable object_offset=000064 query_bytes=000048 region_bytes=00004096
portable.sync operation=_Mtx_init_in_situ reason=query-failed query_bytes=0 query_bytes=48 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=not-writable query_bytes=48 region_bytes=4096 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=outside-region query_bytes=48 region_bytes=4096
portable.sync operation=_Mtx_init_in_situ reason=query-failed bytes=80 query_bytes=48 native_error=487
portable.sync operation=_Mtx_init_in_situ reason=query-failed query_bytes=0 region_bytes=0 kernel_query=found kernel_readable=1 kernel_writable=1 kernel_executable=0 kernel_remaining_bytes=4096
portable.sync operation=_Cnd_init_in_situ reason=not-committed object_offset=64 query_bytes=48 region_bytes=4096 kernel_query=missing kernel_readable=0 kernel_writable=0 kernel_executable=0 kernel_remaining_bytes=0
portable.sync operation=_Mtx_destroy_in_situ reason=unknown-object kernel_query=unavailable kernel_readable=0 kernel_writable=0 kernel_executable=0 kernel_remaining_bytes=0000
portable.sync operation=_Cnd_destroy_in_situ reason=unknown-object
portable.sync operation=_Mtx_init_in_situ reason=unknown-object
portable.sync operation=_Cnd_init_in_situ reason=not-writable kernel_query=found kernel_readable=1 kernel_writable=0 kernel_executable=1 kernel_remaining_bytes=9007199254740993
EOF
for backend in posix sdl; do
    for requested in -15 -2 0 2 15; do
        for result in 0 1; do
            for restored in 0 1; do
                scheduler="portable.scheduler operation=set-priority backend=$backend requested=$requested requested_nice=-5 applied_nice=10 result=$result native_error=0 posix_error=13 restore_error=22 restored=$restored"
                printf '%s object=0x1111222233334444 address=0x5555666677778888 pid=581913 tid=581914 path="/home/scheduler-private-owner" sdl_error="secret-scheduler-value requested=581915 native_error=581916" unknown=secret-scheduler-value\n' "$scheduler" >> "$OUT/session/stderr.txt"
                printf '%s\n' "$scheduler" >> "$OUT/expected.txt"
            done
        done
    done
done
cat >> "$OUT/session/stderr.txt" <<'EOF'
portable.scheduler operation=set-priority backend=posix requested=-2147483648 requested_nice=-20 applied_nice=-20 result=1 native_error=0 posix_error=0
portable.scheduler operation=set-priority backend=sdl requested=2147483647 requested_nice=19 applied_nice=19 result=0 native_error=13 posix_error=13 restored=0
portable.scheduler operation=set-affinity backend=posix requested=581913
portable.scheduler operation=set-priority backend=other requested=581913
portable.scheduler operation=set-priority backend=posix requested=-2 result=0 native_error=-13 posix_error=581913
portable.scheduler operation=set-priority backend=sdl requested=0 result=2 native_error=581913
portable.scheduler operation=set-priority backend=posix requested=0x2 requested_nice=581913
portable.scheduler operation=set-priority backend=posix requested=0 requested_nice=1.0 applied_nice=581913
portable.scheduler operation=set-priority backend=posix requested=0 path="/home/scheduler-private-owner requested=581913 native_error=581914 tail"
portable.scheduler operation=set-priority backend=sdl requested=0 sdl_error=secret-scheduler-value requested=581913 native_error=581914
portable.scheduler operation=set-priority backend=sdl requested=0 unknown=1 requested=581913
portable.scheduler operation=set-priority backend=sdl requested=0 requested=581913 native_error=581914
portable.scheduler operation=set-priority backend=sdl;secret-scheduler-value requested=581913
portable.scheduler operation=set-priority backend=posix requested=+1 requested_nice=581913
portable.scheduler operation=set-priority backend=posix requested=0 restored=01 restore_error=581913
portable.scheduler operation=set-priority backend=posix requested=0 restore_error=0x5 native_error=581913
portable.scheduler operation=set-priority backend=posix requested=0 pid=581913 requested=581914
portable.scheduler operation=set-priority backend=posix requested=0 tid=581913 requested_nice=581914
portable.scheduler operation=set-priority backend=SDL requested=581913
portable.scheduler operation=set-priority backend=posix requested=0 native_error=0 posix_error=-1 restored=1
EOF
cat >> "$OUT/expected.txt" <<'EOF'
portable.scheduler operation=set-priority backend=posix requested=-2147483648 requested_nice=-20 applied_nice=-20 result=1 native_error=0 posix_error=0
portable.scheduler operation=set-priority backend=sdl requested=2147483647 requested_nice=19 applied_nice=19 result=0 native_error=13 posix_error=13 restored=0
portable.scheduler
portable.scheduler operation=set-priority
portable.scheduler operation=set-priority backend=posix requested=-2 result=0
portable.scheduler operation=set-priority backend=sdl requested=0
portable.scheduler operation=set-priority backend=posix
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority backend=sdl requested=0
portable.scheduler operation=set-priority backend=sdl requested=0
portable.scheduler operation=set-priority backend=sdl requested=0
portable.scheduler operation=set-priority
portable.scheduler operation=set-priority backend=posix
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority backend=posix requested=0
portable.scheduler operation=set-priority
portable.scheduler operation=set-priority backend=posix requested=0 native_error=0
EOF
for queried_buffer in no yes; do
    qb=0; [ "$queried_buffer" = no ] || qb=1
    for queried_shared in no yes; do
        qs=0; [ "$queried_shared" = no ] || qs=1
        for enabled_buffer in no yes; do
            eb=0; [ "$enabled_buffer" = no ] || eb=1
            for enabled_shared in no yes; do
                es=0; [ "$enabled_shared" = no ] || es=1
                for buffer_cas in no yes; do
                    bc=0; [ "$buffer_cas" = no ] || bc=1
                    printf '[0] Vulkan float32 atomic add: queried buffer=%s shared=%s; enabled buffer=%s shared=%s; buffer CAS emulation=%s\n' "$queried_buffer" "$queried_shared" "$enabled_buffer" "$enabled_shared" "$buffer_cas" >> "$OUT/session/stderr.txt"
                    printf 'portable.vulkan queried_buffer=%s queried_shared=%s enabled_buffer=%s enabled_shared=%s buffer_cas=%s\n' "$qb" "$qs" "$eb" "$es" "$bc" >> "$OUT/expected.txt"
                done
            done
        done
    done
done
# No malformed line is projected, including otherwise valid lines with private tails.
cat >> "$OUT/session/stderr.txt" <<'EOF'
[1] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes
 [0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes
secret-vulkan-value [0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes
[0] Vulkan float32 atomic Add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes
[0] Vulkan float32 atomic add: queried buffer=YES shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes
[0] Vulkan float32 atomic add: queried buffer=no shared=1; enabled buffer=no shared=yes; buffer CAS emulation=yes
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=true shared=yes; buffer CAS emulation=yes
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=nope; buffer CAS emulation=yes
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=0
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes;secret-vulkan-value
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes path="/home/vulkan-private-owner" object=0xabcdef1234567890 account=vulkan-private-owner
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes portable.vulkan queried_buffer=581913
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes secret-vulkan-value
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS
[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes emulation=no
EOF
printf '[0] Vulkan float32 atomic add: queried buffer=no shared=yes; enabled buffer=no shared=yes; buffer CAS emulation=yes \n' >> "$OUT/session/stderr.txt"
: > "$OUT/session/stdout.txt"
: > "$OUT/expected.stdout.txt"
for indent in '' '  '; do
    for symbol in '' C17.worker-join-timeout 'MSVCP140.dll!_Mtx_init_in_situ'; do
        printf '%swhole BOOT mode=portable status=3 masks=7/9 entries=9007199254740993 stop=%s; guest shutdown=2 runtime destroy=3\n' "$indent" "$symbol" >> "$OUT/session/stdout.txt"
        printf 'portable.result mode=portable status=3 real_milestones=7 diagnostic_milestones=9 entries=9007199254740993 stop=%s guest_shutdown=2 runtime_destroy=3\n' "${symbol:-none}" >> "$OUT/expected.stdout.txt"
    done
    for count in 0 9007199254740993; do
        printf '%sPORTABLE session ended normally: the game called exit(0), %s of %s exit functions completed, runtime released\n' "$indent" "$count" "$count" >> "$OUT/session/stdout.txt"
        printf 'portable.termination normal=1 guest_exit=0 exit_completed=%s exit_registered=%s runtime_released=1\n' "$count" "$count" >> "$OUT/expected.stdout.txt"
    done
done
cat >> "$OUT/session/stdout.txt" <<'EOF'
whole BOOT mode=real status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=-3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7 entries=1 stop=; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=0x1 stop=; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=MSVCP140.dll!_Thrd_join; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=/home/shutdown-private-owner/Aborted; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=C17.worker-join-timeout; guest shutdown=2 runtime destroy=3 account=secret-shutdown-value
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3;secret-shutdown-value
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3 object=0xabcddcba98765432
secret-shutdown-value whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3
 whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3
   whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=secret-shutdown-value
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=
/home/shutdown-private-owner/secret-shutdown-value; guest shutdown=2 runtime destroy=3
whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2
runtime destroy=3 path=/home/shutdown-private-owner
PORTABLE session ended normally: the game called exit(1), 1 of 1 exit functions completed, runtime released
PORTABLE session ended normally: the game called exit(0), 1 of 2 exit functions completed, runtime released
PORTABLE session ended normally: the game called exit(0), 9007199254740992 of 9007199254740993 exit functions completed, runtime released
PORTABLE session ended normally: the game called exit(0), 0x1 of 0x1 exit functions completed, runtime released
PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released path=/home/shutdown-private-owner
PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released;secret-shutdown-value
secret-shutdown-value PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released
 PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released
   PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released
PORTABLE session ended normally: the game called exit(0), 1 of
/home/shutdown-private-owner exit functions completed, runtime released
EOF
printf 'whole BOOT mode=portable status=3 masks=7/9 entries=1 stop=; guest shutdown=2 runtime destroy=3 \n' >> "$OUT/session/stdout.txt"
printf 'PORTABLE session ended normally: the game called exit(0), 1 of 1 exit functions completed, runtime released \n' >> "$OUT/session/stdout.txt"
printf '  whole BOOT mode=portable status=3 masks=0/0 entries=42 stop=; guest shutdown=2 runtime destroy=3\n' > "$OUT/run/game.stdout.txt"
printf 'portable.sync operation=_Mtx_init_in_situ reason=not-writable bytes=80 native_error=13 object=0xabcdefabcdefabcd region=4886718350 allocation=4886718351 path="/home/sync-private-owner"\n' > "$OUT/run/game.stderr.txt"
sh "$OUT/package/fgo-diagnostics.sh" --run "$OUT/run" --session "$OUT/session" --output "$OUT/diagnostics" --dry-run > "$OUT/preview.txt"
[ ! -e "$OUT/diagnostics" ]
sh "$OUT/package/fgo-diagnostics.sh" --run "$OUT/run" --session "$OUT/session" --output "$OUT/diagnostics" --archive > "$OUT/collector.stdout.txt"
count=0
for directory in "$OUT/diagnostics/"*/; do
    count=$((count+1))
    cmp -s "$OUT/expected.txt" "$directory/logs/session.stderr.txt"
    cmp -s "$OUT/expected.stdout.txt" "$directory/logs/session.stdout.txt"
    grep -Fxq 'portable.result mode=portable status=3 real_milestones=0 diagnostic_milestones=0 entries=42 stop=none guest_shutdown=2 runtime_destroy=3' "$directory/logs/game.stdout.txt"
    grep -Fxq 'portable.sync operation=_Mtx_init_in_situ reason=not-writable bytes=80 native_error=13' "$directory/logs/game.stderr.txt"
    if grep -R -Eq 'secret-sync-value|secret-scheduler-value|secret-vulkan-value|secret-shutdown-value|sync-private-owner|scheduler-private-owner|vulkan-private-owner|shutdown-private-owner|/home/|1111222233334444|5555666677778888|9999aaaabbbbcccc|0x123456789abcdef0|0xabcdefabcdefabcd|0xabcdef1234567890|0xabcddcba98765432|48867183[0-9]+|58191[3-6]|(^|[[:space:]])(object|region|allocation|region_base|allocation_base|object_address|region_address|allocation_address|kernel_region_base|kernel_path|path|account|unknown|pid|tid|address|sdl_error)=' "$directory"; then
        printf 'technical projection leaked an excluded fixture field\n' >&2; exit 1
    fi
done
[ "$count" -eq 1 ]
count=0
for archive in "$OUT/diagnostics/"*.tar.gz; do
    count=$((count+1))
    tar -tzf "$archive" > "$OUT/archive-members.txt"
    if grep -Eq 'session/stderr|expected.txt|secret-sync|sync-private-owner' "$OUT/archive-members.txt"; then exit 1; fi
    python - "$archive" <<'PY'
import sys
import tarfile

with tarfile.open(sys.argv[1], "r:gz") as archive:
    members = archive.getmembers()
    assert members, "diagnostic archive is empty"
    for member in members:
        assert member.uid == 0 and member.gid == 0, (
            f"non-normalized owner IDs in {member.name}: {member.uid}/{member.gid}"
        )
        assert member.uname == "" and member.gname == "", (
            f"account name retained in archive header for {member.name}"
        )
    print(f"Archive ownership privacy passed ({len(members)} members).")
PY
done
[ "$count" -eq 1 ]
printf 'Technical privacy contract passed (40 sync combinations, 13 offset guards, 6 kernel cases, 42 scheduler cases, 18 malicious scheduler tails, 32 Vulkan combinations, 16 malformed Vulkan lines, 6 final summaries, 4 normal terminations, malformed shutdown/path/newline rejection).\nArtifacts: %s\n' "$OUT"
