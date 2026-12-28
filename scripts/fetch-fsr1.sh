#!/bin/sh
# Pinned AMD FidelityFX Super Resolution 1 (FSR 1: EASU upscaling + RCAS sharpening) for the Vulkan renderer's scaling pass.
#
#   sh scripts/fetch-fsr1.sh            # download (if needed) and verify
#   sh scripts/fetch-fsr1.sh verify     # only check already downloaded files against the pins
#
# What is fetched: three files of the official GPUOpen repository GPUOpen-Effects/FidelityFX-FSR at commit
# a21ffb8f6c13233ba336352bdff293894c706575 ("FidelityFX FSR v1.0.2", 2021-11-15), over HTTPS from raw.githubusercontent.com:
# ffx-fsr/ffx_a.h, ffx-fsr/ffx_fsr1.h and license.txt (MIT, Copyright (c) 2021 Advanced Micro Devices, Inc.). They land in
# build/deps/fidelityfx-fsr1 (ignored; never committed). The SHA-256 pins below were recorded on 2026-10-15; the files' git
# blob hashes were checked equal to the ones GitHub's API reports for that commit (d04bff55..., 4e0b3d54..., 324cba59...).
# A file that does not match its pin is refused. The renderer only compiles the headers into its own shader; no binary.
set -e
COMMIT=a21ffb8f6c13233ba336352bdff293894c706575
BASE_URL="https://raw.githubusercontent.com/GPUOpen-Effects/FidelityFX-FSR/$COMMIT"
ROOTU="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOTU/build/deps/fidelityfx-fsr1"
PINS="ffx-fsr/ffx_a.h:f60e2722fcd13989523b9164d776ab382b3692791767f3bf8bb19967f763f3fb
ffx-fsr/ffx_fsr1.h:93c3922362ea7fc99cbcc698ca30c98de4f8c246d1fbb0b09e015ddef38ce3a5
license.txt:db089274ce766da70f5b7d791029c3486f9f9e27c8c79c652689603d3192e802"

verify() {
    ok=0
    for entry in $PINS; do
        path="${entry%%:*}"; want="${entry##*:}"; file="$OUT/$(basename "$path")"
        [ -f "$file" ] || { echo "missing $file"; ok=1; continue; }
        got="$(sha256sum "$file" | cut -d' ' -f1)"
        if [ "$got" = "$want" ]; then echo "$(basename "$path") matches its pin"; else echo "$(basename "$path"): SHA-256 $got, pinned $want"; ok=1; fi
    done
    return $ok
}

mkdir -p "$OUT"
if [ "$1" = verify ]; then verify; exit $?; fi
for entry in $PINS; do
    path="${entry%%:*}"; file="$OUT/$(basename "$path")"
    [ -f "$file" ] && continue
    echo "fetching $BASE_URL/$path"
    curl -fsSL --proto '=https' --tlsv1.2 -m 300 -o "$file.part" "$BASE_URL/$path"
    mv "$file.part" "$file"
done
verify || { echo "refusing files that do not match the pins (delete them to fetch again)"; exit 1; }
printf '{"name":"FidelityFX-FSR","commit":"%s","license":"MIT","files":["ffx_a.h","ffx_fsr1.h","license.txt"]}\n' "$COMMIT" > "$OUT/fgo-pin.json"
echo "FSR 1 headers in $(cygpath -m "$OUT" 2>/dev/null || echo "$OUT")"
