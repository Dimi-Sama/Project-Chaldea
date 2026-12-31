#!/bin/sh
# Project Chaldea: the Linux x86-64 package made from build/player-linux (PLAYER=1 scripts/qa/build-linux.sh).
#
#   sh scripts/linux/package.sh                       for players
#   FGO_PACKAGE_TESTS=1 sh scripts/linux/package.sh   with the tests, for another computer (580 MB more, unpacked)
#
# Writes build/linux-package/project-chaldea-linux-x86_64-<commit>.tar.gz (and its .sha256). Contents: the game
# runner and fgo-profiles, the package's tests and their golden data, the owned runtime settings, the shell launcher scripts (and the launcher), the
# self-test, the Vulkan feature check and README-LINUX.md, with a manifest of hashes.
#
# It contains no translated game code: the launcher recompiles the player's own game on their machine with share/recomp
# (clang, compiler-rt and mold, collected in build/recomp-tools-linux; docs/RECOMPILE.md). It never contains the game's
# files, the language pack, saves, profiles, shader caches or any run output.
set -eu
umask 077
ROOTU="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd -P)"
B=${FGO_LINUX_BUILD_DIR:-$ROOTU/build/player-linux}
B=$(CDPATH= cd -- "$B" && pwd -P) || { echo 'Linux build directory unavailable' >&2; exit 2; }
[ -f "$B/fgo-arcade-portable" ] || { echo "Linux runner missing: build the Linux tree first (docs/LINUX.md)"; exit 2; }
command -v python >/dev/null 2>&1 || { echo 'python is needed to create an archive with explicit Linux permissions' >&2; exit 2; }
SYSROOT=${FGO_LINUX_SYSROOT:-}
if [ -z "$SYSROOT" ] && [ -f "$B/CMakeCache.txt" ]; then
    SYSROOT=$(sed -n 's/^FGO_LINUX_SYSROOT:PATH=//p' "$B/CMakeCache.txt" | head -n 1 | tr -d '\r')
fi
[ -n "$SYSROOT" ] || SYSROOT="$ROOTU/build/deps/linux-sysroot-bullseye-amd64"
pin_info=$(python - "$SYSROOT/fgo-pin.json" <<'PY'
import json, re, sys
try:
    with open(sys.argv[1], encoding='utf-8') as f:
        pin = json.load(f)
    # Closed metadata allowlist; never include personal build/source paths from a pin file.
    result = {}
    if pin.get('name') == 'debian_bullseye_amd64_sysroot':
        result['name'] = pin['name']
    for key, pattern in [('sha256', r'[0-9a-fA-F]{64}'), ('glibc', r'[0-9.]+'), ('gcc', r'[0-9.]+')]:
        value = str(pin.get(key, ''))
        if re.fullmatch(pattern, value):
            result[key] = value
    print(json.dumps(result, sort_keys=True) if result else 'unavailable (unrecognized pin metadata)')
except (OSError, ValueError, TypeError):
    print('unavailable (sysroot pin not readable)')
PY
)
commit="$(git -C "$ROOTU" rev-parse --short HEAD)"
dirty="$(git -C "$ROOTU" status --porcelain --untracked-files=no | head -n 1)"
[ -z "$dirty" ] || commit="$commit-modified"
name="project-chaldea-linux-x86_64-$commit"
OUTDIR=${FGO_LINUX_PACKAGE_DIR:-$ROOTU/build/linux-package}
mkdir -p -- "$OUTDIR"
OUTDIR=$(CDPATH= cd -- "$OUTDIR" && pwd -P)
STAGING=$(mktemp -d "$OUTDIR/.fgo-stage-XXXXXX")
ARCHIVE_TMP=
# Cleanup is restricted to this invocation's fresh, marked, canonical staging directory.
touch "$STAGING/.owned-fgo-stage"
cleanup() {
    [ -n "${STAGING:-}" ] && [ -d "$STAGING" ] && [ ! -L "$STAGING" ] || return 0
    case "$STAGING" in "$OUTDIR"/.fgo-stage-*) ;; *) return 1 ;; esac
    [ "$(CDPATH= cd -- "$STAGING/.." && pwd -P)" = "$OUTDIR" ] && [ -f "$STAGING/.owned-fgo-stage" ] || return 1
    rm -rf -- "$STAGING"
    case "${ARCHIVE_TMP:-}" in "$OUTDIR"/.fgo-archive-*) [ ! -L "$ARCHIVE_TMP" ] && rm -f -- "$ARCHIVE_TMP" ;; esac
}
trap cleanup 0
trap 'exit 130' INT
trap 'exit 143' TERM
STAGE="$STAGING/$name"
mkdir -p "$STAGE/bin" "$STAGE/data"
[ "${FGO_PACKAGE_TESTS:-0}" != 1 ] || mkdir -p "$STAGE/tests/data"
cache_path() {
    if [ -f "$B/CMakeCache.txt" ]; then sed -n "s/^$1:[^=]*=//p" "$B/CMakeCache.txt" | head -n 1 | tr -d '\r'; fi
}
FSR_ROOT=${FGO_FSR1_ROOT:-$(cache_path FGO_FSR1_ROOT)}
if [ -z "$FSR_ROOT" ]; then FSR_ROOT="$ROOTU/build/deps/fidelityfx-fsr1"
elif [ ! -f "$FSR_ROOT/ffx_fsr1.h" ]; then echo 'configured FSR root is unavailable; cannot package its runtime shader inputs' >&2; exit 2; fi
if [ -f "$FSR_ROOT/ffx_fsr1.h" ] || [ -f "$FSR_ROOT/ffx_a.h" ]; then
    # Exact existing scripts/fetch-fsr1.sh pins. No fetching or dependency-tree mutation.
    for entry in \
        ffx_a.h:f60e2722fcd13989523b9164d776ab382b3692791767f3bf8bb19967f763f3fb \
        ffx_fsr1.h:93c3922362ea7fc99cbcc698ca30c98de4f8c246d1fbb0b09e015ddef38ce3a5 \
        license.txt:db089274ce766da70f5b7d791029c3486f9f9e27c8c79c652689603d3192e802; do
        file=${entry%%:*}; want=${entry#*:}
        [ -f "$FSR_ROOT/$file" ] || { printf 'missing pinned FSR file: %s\n' "$file" >&2; exit 2; }
        got=$(sha256sum "$FSR_ROOT/$file" | cut -d' ' -f1)
        [ "$got" = "$want" ] || { printf 'refused FSR hash mismatch: %s\n' "$file" >&2; exit 2; }
    done
    python - "$FSR_ROOT/fgo-pin.json" <<'PY'
import json, sys
with open(sys.argv[1], encoding='utf-8') as f:
    pin = json.load(f)
if pin.get('name') != 'FidelityFX-FSR' or pin.get('commit') != 'a21ffb8f6c13233ba336352bdff293894c706575' or pin.get('license') != 'MIT':
    raise SystemExit('refused unrecognized FSR pin')
PY
    mkdir -p "$STAGE/share/fsr1"
    cp "$FSR_ROOT/ffx_a.h" "$FSR_ROOT/ffx_fsr1.h" "$FSR_ROOT/license.txt" "$FSR_ROOT/fgo-pin.json" "$STAGE/share/fsr1/"
fi
SDL_ROOT=${FGO_SDL3_ROOT:-$(cache_path FGO_SDL3_ROOT)}
GLSLANG_ROOT=${FGO_GLSLANG_ROOT:-$(cache_path FGO_GLSLANG_ROOT)}
if [ -n "$SDL_ROOT" ]; then
    [ -f "$SDL_ROOT/SDL3-LICENSE.txt" ] || { echo 'configured static SDL3 prefix is missing its license' >&2; exit 2; }
    mkdir -p "$STAGE/share/licenses"
    cp "$SDL_ROOT/SDL3-LICENSE.txt" "$STAGE/share/licenses/"
fi
if [ -n "$GLSLANG_ROOT" ]; then
    license="$GLSLANG_ROOT/glslang-LICENSE.txt"
    [ -f "$license" ] || license="$GLSLANG_ROOT/../src/LICENSE.txt"
    [ -f "$license" ] || { echo 'configured static glslang prefix/source is missing its license' >&2; exit 2; }
    mkdir -p "$STAGE/share/licenses"
    cp "$license" "$STAGE/share/licenses/glslang-LICENSE.txt"
fi
# The runner with the game linked in (build/linux) is over 100 MB; it must never be packaged.
[ "$(stat -c %s "$B/fgo-arcade-portable")" -lt 40000000 ] || { echo 'refused: this runner contains the translated game' >&2; exit 3; }
cp "$B/fgo-arcade-portable" "$STAGE/bin/"
TOOLS=${FGO_RECOMP_TOOLS:-$ROOTU/build/recomp-tools-linux}
[ ! -f "$ROOTU/scripts/qa/local.sh" ] || . "$ROOTU/scripts/qa/local.sh" # where things are on this PC
RUST=${FGO_DEPS:-$ROOTU/build/deps}/rust
LICENSES=$(ls -d "$RUST"/rustup/toolchains/*/share/doc/rust/licenses | head -n 1)
UNRAR=$(ls "$RUST"/cargo/registry/src/*/unrar_sys-*/vendor/unrar/license.txt | head -n 1)
for f in "$TOOLS/clang" "$TOOLS/mold" "$TOOLS/libclang_rt.builtins.a" "$TOOLS/mold-LICENSE.txt" "$LICENSES/LLVM-exception.txt" "$UNRAR"; do
    [ -f "$f" ] || { printf 'recompiler file missing: %s\n' "$f" >&2; exit 2; }
done
mkdir -p "$STAGE/share/recomp" "$STAGE/share/licenses"
cp "$TOOLS/clang" "$TOOLS/mold" "$TOOLS/libclang_rt.builtins.a" "$STAGE/share/recomp/"
{ echo "clang and compiler-rt (share/recomp) are part of the LLVM Project, https://llvm.org,"
  echo "under the Apache License 2.0 with LLVM exceptions:"; echo; cat "$LICENSES/LLVM-exception.txt"; echo; cat "$LICENSES/Apache-2.0.txt"; } > "$STAGE/share/licenses/LLVM.txt"
cp "$TOOLS/mold-LICENSE.txt" "$STAGE/share/licenses/mold.txt"
cp "$UNRAR" "$STAGE/share/licenses/unrar.txt"
cp "$ROOTU/apps/recomp-rs/sleigh/LICENSE-ghidra.txt" "$STAGE/share/licenses/Ghidra-SLEIGH.txt"
FSR2=$(find "${FGO_DEPS:-$ROOTU/build/deps}/fidelityfx-fsr2" -maxdepth 3 -iname 'LICENSE.txt' | head -n 1)
[ -f "$FSR2" ] || { echo 'the licence of FSR 2 is missing' >&2; exit 2; }
cp "$FSR2" "$STAGE/share/licenses/AMD-FSR2.txt"
cp "$ROOTU/src/runtime/overlay/LICENSE-UNIFONT-OFL.txt" "$STAGE/share/licenses/Unifont.txt"
python "$ROOTU/scripts/package_check.py" licenses "$RUST/cargo/registry/src" "$STAGE/share/licenses/Rust-crates.txt" "$ROOTU/apps/launcher-rs/Cargo.lock" "$ROOTU/src/runtime-rs/Cargo.lock"
# The launcher (apps/launcher-rs, cross-built by scripts/build-launcher-rs.sh linux): one file, no toolkit to bundle.
LAUNCHER=${FGO_LAUNCHER:-$ROOTU/build/launcher-rs/x86_64-unknown-linux-gnu/release/fgo-launcher-rs}
[ -f "$LAUNCHER" ] || { echo "launcher missing: run sh scripts/build-launcher-rs.sh linux first" >&2; exit 2; }
cp "$LAUNCHER" "$STAGE/bin/fgo-launcher-rs"
PROFILES=$(dirname "$LAUNCHER")/fgo-profiles
[ -f "$PROFILES" ] || { echo "fgo-profiles missing beside the launcher: run sh scripts/build-launcher-rs.sh linux first" >&2; exit 2; }
cp "$PROFILES" "$STAGE/bin/"
# The DLSS module: the one file with NVIDIA code (modules/dlss), loaded by the game from <package>/lib/dlss (vk_upscale_dlss.cpp).
# NVIDIA's own runtime is not here: the launcher downloads it from NVIDIA (apps/launcher-rs/src/core/upscalers.rs).
DLSS_ROOT=${FGO_DLSS_ROOT:-$(cache_path FGO_DLSS_ROOT)}
[ -n "$DLSS_ROOT" ] || DLSS_ROOT="$ROOTU/build/deps/nvidia-dlss-310.9.16"
DLSS_MODULE="$B/libchaldea_dlss.so"
[ -f "$DLSS_MODULE" ] && [ -f "$DLSS_ROOT/LICENSE.txt" ] || { echo "the DLSS module or NVIDIA's LICENSE.txt is missing ($DLSS_MODULE, $DLSS_ROOT)" >&2; exit 2; }
if grep -qa NVSDK_NGX_VULKAN "$STAGE/bin/fgo-arcade-portable"; then echo "NVIDIA code in the game's program" >&2; exit 1; fi
mkdir -p "$STAGE/lib/dlss" "$STAGE/share/licenses"
cp "$DLSS_MODULE" "$STAGE/lib/dlss/"
cp "$DLSS_ROOT/LICENSE.txt" "$STAGE/share/licenses/NVIDIA-DLSS-SDK-LICENSE.txt"
cp "$ROOTU/modules/dlss/LICENSE" "$STAGE/share/licenses/DLSS-module.txt"
# The FSR 4 module (modules/fsr4, MIT). AMD's shaders are not in it: the launcher takes them out of the DLL it downloads from AMD.
[ -f "$B/libchaldea_fsr4.so" ] || { echo "the FSR 4 module is missing ($B/libchaldea_fsr4.so)" >&2; exit 2; }
[ "$(wc -c < "$B/libchaldea_fsr4.so")" -lt 2000000 ] || { echo "the FSR 4 module is too big: is AMD's data in it?" >&2; exit 1; }
mkdir -p "$STAGE/lib/fsr4"
cp "$B/libchaldea_fsr4.so" "$STAGE/lib/fsr4/"
{ cat "$ROOTU/modules/fsr4/LICENSE"; printf '\n\nAMD FidelityFX SDK, whose headers and open code it follows:\n\n'; cat "$ROOTU/modules/fsr4/LICENSE-AMD-FidelityFX.md"; } > "$STAGE/share/licenses/FSR4-module.txt"
tests='arcade_service cabinet_service credit_configuration title_service local_profile local_master local_summon
local_issue local_sortie local_quest local_event language_pack local_play digital_deck cpu_topology
profile_store host_save device_service network_state virtual_lan free_play audio_output portable_bootstrap game_input ingame_overlay
boot_worker_host boot_thread_primitives boot_atomic_memory lift_atomic_native vk_glsl_contract guest_crt display_mode startup_contract win32_memory boot_display'
[ "${FGO_PACKAGE_TESTS:-0}" = 1 ] || tests=
for t in $tests; do
    [ -f "$B/${t}_tests" ] || { printf 'required Linux test missing: %s_tests\n' "$t" >&2; exit 2; }
    cp "$B/${t}_tests" "$STAGE/tests/"
done
[ -z "$tests" ] || cp "$ROOTU/tests/data/guest_crt_golden.txt" "$STAGE/tests/data/"
cp "$ROOTU/experiments/runtime-boot/data/runtime.cfg" "$ROOTU/experiments/runtime-boot/data/manifest.txt" "$STAGE/data/"
for script in fgo-play.sh fgo-diagnostics.sh check-vulkan-features.sh ${tests:+fgo-selftest.sh fgo-check.sh}; do
    cp "$ROOTU/scripts/linux/$script" "$STAGE/"
done
cp "$ROOTU/scripts/linux/fgo-install-launcher.sh" "$ROOTU/scripts/linux/fgo-steamdeck.sh" "$STAGE/"
# the click-to-play entry points: the desktop entry, the icon, the start script and the first-read instructions
cp "$ROOTU/packaging/linux/start-launcher.sh" "$STAGE/bin/start-launcher.sh"
cp "$ROOTU/packaging/linux/Project Chaldea.desktop" "$STAGE/Project Chaldea.desktop"
cp "$ROOTU/packaging/linux/fgo-arcade.png" "$STAGE/fgo-arcade.png"
tr -d '\015' < "$ROOTU/packaging/linux/README-FIRST.txt" > "$STAGE/README-FIRST.txt"
tr -d '\015' < "$STAGE/bin/start-launcher.sh" > "$STAGE/bin/start-launcher.sh.lf" && mv "$STAGE/bin/start-launcher.sh.lf" "$STAGE/bin/start-launcher.sh"
tr -d '\015' < "$STAGE/Project Chaldea.desktop" > "$STAGE/desktop.lf" && mv "$STAGE/desktop.lf" "$STAGE/Project Chaldea.desktop"
cp "$ROOTU/docs/LINUX.md" "$STAGE/README-LINUX.md"
cp "$ROOTU/docs/STEAM-DECK.md" "$STAGE/README-STEAM-DECK.md"
cp "$ROOTU/packaging/recomplauncher/recomplauncher.json" "$STAGE/"
mkdir -p "$STAGE/share/licenses" && cp "$ROOTU/LICENSE" "$ROOTU/THIRD-PARTY.md" "$STAGE/share/licenses/"
# shell scripts with LF line ends and the executable bit (the archive records it)
for f in "$STAGE"/*.sh; do tr -d '\r' < "$f" > "$f.lf" && mv "$f.lf" "$f"; done
# names stay for crash reports, the rest of the debug data is not for players
"${FGO_LLVM:-/c/Program Files/LLVM}/bin/llvm-strip" --strip-debug "$STAGE/bin/fgo-arcade-portable" "$STAGE/bin/fgo-launcher-rs" "$STAGE/bin/fgo-profiles" "$STAGE/lib/dlss/libchaldea_dlss.so" "$STAGE/lib/fsr4/libchaldea_fsr4.so"
[ -z "$tests" ] || chmod 755 "$STAGE"/tests/*_tests
chmod 755 "$STAGE"/*.sh "$STAGE"/bin/* "$STAGE/Project Chaldea.desktop"
{
    echo "package  $name"
    echo "commit   $(git -C "$ROOTU" rev-parse HEAD)${dirty:+ (working tree modified)}"
    echo "built    $(date -u +%Y-%m-%dT%H:%M:%SZ) by scripts/linux/package.sh"
    echo "sysroot  $pin_info"
    echo "game     no game code or files inside; the launcher recompiles the player's own game"
    echo "dlss     module in lib/dlss; NVIDIA's runtime is downloaded by the launcher"
    echo "fsr4     module in lib/fsr4; its data is made by the launcher from AMD's own DLL"
    echo "deps     fsr2 $(basename "$(cache_path FGO_FSR2_ROOT)"), sdl3 $(basename "$(dirname "$(cache_path FGO_SDL3_ROOT)")"), glslang $(basename "$(dirname "$(cache_path FGO_GLSLANG_ROOT)")"), dlss $(basename "$DLSS_ROOT")"
    echo
    (CDPATH= cd -- "$STAGE" && find . -type f ! -name MANIFEST.txt | LC_ALL=C sort | while IFS= read -r f; do sha256sum "$f"; done)
} > "$STAGE/MANIFEST.txt"
python "$ROOTU/scripts/package_check.py" paths "$STAGE"
# nothing of the game or of a session may be in the package
if (CDPATH= cd -- "$STAGE" && find . \( -iname '*.exe' -o -iname '*.farc' -o -iname '*.fgs' -o -iname '*.local' -o -iname '*.bmp' -o -iname 'ago*' -o -iname 'libfgo-game*' \) | grep -q .); then
    echo "refused: game or save files found in the staging directory"; exit 3
fi
mkdir -p "$OUTDIR"
# the archive is written with explicit modes (this file system does not keep the executable bit): programs and scripts
# 755, everything else 644, owner and group root
ARCHIVE_TMP=$(mktemp "$OUTDIR/.fgo-archive-XXXXXX")
python - "$STAGING" "$name" "$ARCHIVE_TMP" <<'PY'
import os, sys, tarfile
stage, name, out = sys.argv[1], sys.argv[2], sys.argv[3]
def executable(rel):
    return rel.endswith('.sh') or rel in (name + '/share/recomp/clang', name + '/share/recomp/mold') or rel == name + '/Project Chaldea.desktop' or (rel.startswith(name + '/bin/') and not rel.endswith('.conf')) or (rel.startswith(name + '/tests/') and rel.endswith('_tests'))
with tarfile.open(out, 'w:gz', format=tarfile.PAX_FORMAT) as t:
    for root, dirs, files in os.walk(os.path.join(stage, name)):
        dirs.sort()
        for entry in [root] + sorted(os.path.join(root, f) for f in files):
            rel = os.path.relpath(entry, stage).replace(os.sep, '/')
            info = t.gettarinfo(entry, rel)
            info.uid = info.gid = 0; info.uname = info.gname = 'root'
            info.mode = 0o755 if info.isdir() or executable(rel) else 0o644
            if info.isdir(): t.addfile(info)
            else:
                with open(entry, 'rb') as f: t.addfile(info, f)
PY
mv -f -- "$ARCHIVE_TMP" "$OUTDIR/$name.tar.gz"
ARCHIVE_TMP=
(cd "$OUTDIR" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")
echo "$OUTDIR/$name.tar.gz"
cat "$OUTDIR/$name.tar.gz.sha256"
