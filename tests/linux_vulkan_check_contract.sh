#!/bin/sh
# Mock capability reports only: no driver, Vulkan loader or game execution.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
mkdir -p "$ROOT/build/linux-script-fixtures"
OUT=$(mktemp -d "$ROOT/build/linux-script-fixtures/vulkan-XXXXXX")
mkdir "$OUT/mockbin"
cat > "$OUT/mockbin/timeout" <<'EOF'
#!/bin/sh
[ "$1" = --kill-after=5 ] && [ "$2" = 30 ] || exit 99
shift 2
[ "${FGO_VULKAN_FIXTURE:-normal}" != timeout ] || exit 124
exec "$@"
EOF
cat > "$OUT/mockbin/vulkaninfo" <<'EOF'
#!/bin/sh
case "${FGO_VULKAN_FIXTURE:-normal}" in fail) exit 42 ;; empty) exit 0 ;; esac
padding() { awk 'BEGIN{for(i=0;i<4096;i++)printf " owned padding fixture %06d %096d\n",i,0}'; }
printf 'Instance Extensions:\n VK_KHR_surface : extension revision 25\n'
if [ "${FGO_VULKAN_FIXTURE:-normal}" = nosurface ]; then printf ' VK_KHR_wayland_surface : extension revision 6\n'
else printf ' VK_KHR_xlib_surface : extension revision 6\n'; fi
if [ "${FGO_VULKAN_FIXTURE:-normal}" = long ]; then padding; fi
features='textureCompressionBC geometryShader tessellationShader shaderInt64 samplerAnisotropy independentBlend
fragmentStoresAndAtomics vertexPipelineStoresAndAtomics shaderStorageImageWriteWithoutFormat shaderClipDistance
imageCubeArray shaderImageGatherExtended shaderDrawParameters bufferDeviceAddress timelineSemaphore
runtimeDescriptorArray descriptorBindingPartiallyBound descriptorBindingSampledImageUpdateAfterBind
shaderSampledImageArrayNonUniformIndexing hostQueryReset uniformBufferStandardLayout dynamicRendering synchronization2'
for gpu in 0 1; do
    printf 'GPU%s:\n' "$gpu"
    if [ "$gpu" = 0 ]; then printf ' deviceType = PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU\n deviceName = Fixture Integrated\n'
    else printf ' deviceType = PHYSICAL_DEVICE_TYPE_DISCRETE_GPU\n deviceName = Fixture Discrete\n'; fi
    if [ "${FGO_VULKAN_FIXTURE:-normal}" = badapi ]; then printf ' apiVersion = 1x3x280 (4202800)\n'
    elif [ "${FGO_VULKAN_FIXTURE:-normal}" = lowapi ]; then printf ' apiVersion = 1.2.280 (4202800)\n'
    else printf ' apiVersion = 1.3.280 (4202800)\n'; fi
    printf ' driverName = Owned mock driver\n VK_KHR_swapchain : extension revision 70\n'
    if [ "${FGO_VULKAN_FIXTURE:-normal}" = long ]; then printf ' driverInfo = Owned first driver information\n'; fi
    for f in $features; do
        value=true
        if [ "$f" = geometryShader ] && { [ "$gpu" = 0 ] || [ "${FGO_VULKAN_FIXTURE:-normal}" = missing ]; }; then value=false; fi
        printf ' %s = %s\n' "$f" "$value"
    done
    if [ "${FGO_VULKAN_FIXTURE:-normal}" = long ]; then
        printf ' shaderSharedFloat32AtomicAdd = true\n VK_EXT_shader_atomic_float : extension revision 1\n'
        padding
        # Repeated fields after the long tail must not replace their first occurrence.
        printf ' deviceName = Wrong repeated device\n driverID = WRONG_REPEATED_DRIVER\n apiVersion = 1.0.0\n driverInfo = Wrong repeated information\n'
    fi
done
EOF
chmod +x "$OUT/mockbin/timeout" "$OUT/mockbin/vulkaninfo"
export PATH="$OUT/mockbin:$PATH"
unset FGO_VK_DEVICE
check() {
    label=$1; expected=$2; shift 2
    set +e
    sh "$ROOT/scripts/linux/check-vulkan-features.sh" "$@" > "$OUT/$label.stdout.txt" 2> "$OUT/$label.stderr.txt"
    code=$?
    set -e
    printf '%s\n' "$code" > "$OUT/$label.exit-status.txt"
    [ "$code" -eq "$expected" ] || { printf '%s expected %s got %s\n' "$label" "$expected" "$code" >&2; exit 1; }
}
check normal 0
grep -q 'GPU0' "$OUT/normal.stdout.txt"; grep -q 'GPU1' "$OUT/normal.stdout.txt"
grep -q 'checking GPU1: the first discrete' "$OUT/normal.stdout.txt"
grep -q 'absent.*customBorderColors' "$OUT/normal.stdout.txt"
check integrated 1 0
grep -q 'MISSING.*geometryShader' "$OUT/integrated.stdout.txt"
FGO_VULKAN_FIXTURE=missing check missing-required 1
FGO_VULKAN_FIXTURE=lowapi check missing-api 1
FGO_VULKAN_FIXTURE=badapi check malformed-api 2
FGO_VULKAN_FIXTURE=nosurface check wayland-alone 1
FGO_VK_DEVICE=0 check env-index 1
FGO_VK_DEVICE=Discrete check env-name 0
FGO_VK_DEVICE=Fixture check env-last-match 0
grep -q 'checking GPU1:' "$OUT/env-last-match.stdout.txt"
FGO_VK_DEVICE=0 check explicit-wins 0 1
FGO_VK_DEVICE=1bogus check renderer-digit-prefix 0
FGO_VK_DEVICE=Nonexistent check unmatched-env 2
check absent-index 2 99
check invalid-index 2 abc
FGO_VULKAN_FIXTURE=timeout check timed-out 2
grep -q 'timed out after 30 seconds' "$OUT/timed-out.stderr.txt"
FGO_VULKAN_FIXTURE=fail check failed-probe 2
grep -q 'exited 42' "$OUT/failed-probe.stderr.txt"
FGO_VULKAN_FIXTURE=empty check empty-probe 2
FGO_VULKAN_FIXTURE=long vulkaninfo > "$OUT/long.vulkaninfo.txt"
[ "$(wc -c < "$OUT/long.vulkaninfo.txt")" -gt 1048576 ]
FGO_VULKAN_FIXTURE=long check long-report 0
[ ! -s "$OUT/long-report.stderr.txt" ]
grep -q 'checking GPU1: the first discrete' "$OUT/long-report.stdout.txt"
grep -Fxq ' deviceName = Fixture Discrete' "$OUT/long-report.stdout.txt"
grep -Fxq ' driverName = Owned mock driver' "$OUT/long-report.stdout.txt"
grep -Fxq ' apiVersion = 1.3.280 (4202800)' "$OUT/long-report.stdout.txt"
grep -Fxq ' driverInfo = Owned first driver information' "$OUT/long-report.stdout.txt"
grep -q 'ok.*shaderSharedFloat32AtomicAdd' "$OUT/long-report.stdout.txt"
grep -q 'ok.*VK_EXT_shader_atomic_float' "$OUT/long-report.stdout.txt"
if grep -Eq 'Wrong repeated|WRONG_REPEATED|1\.0\.0|Broken pipe' "$OUT/long-report.stdout.txt" "$OUT/long-report.stderr.txt"; then exit 1; fi
printf 'Vulkan checker fixture contracts passed; retained evidence: %s\n' "$OUT"
