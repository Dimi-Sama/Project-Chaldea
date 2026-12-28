#!/bin/sh
# FGO Arcade Portable: does this Linux machine's Vulkan device have what the Vulkan renderer needs?
#
#   sh scripts/linux/check-vulkan-features.sh [device-index]
#
# An explicit index overrides FGO_VK_DEVICE. Otherwise the environment uses the renderer's case-sensitive name
# substring/index selection (last match), or defaults to the first discrete GPU, else the first device.
#
# Read-only: runs `vulkaninfo` (vulkan-tools, when installed) and compares the device's features and
# extensions with the list the renderer checks when it creates its device (src/render/vulkan/vk_backend.cpp, the
# `needs[]` table and the optional extensions after it). Nothing is installed, configured or written outside the
# current directory's terminal output. Paste the output in the report back to the developer.
set -u
[ "$#" -le 1 ] || { echo 'usage: check-vulkan-features.sh [device-index]' >&2; exit 2; }
if [ "$#" -eq 1 ]; then case "$1" in ''|*[!0-9]*) echo 'device-index must be a non-negative integer' >&2; exit 2 ;; esac; fi
command -v vulkaninfo >/dev/null 2>&1 || { echo "vulkaninfo not found (package vulkan-tools; nothing installed)"; exit 2; }
command -v timeout >/dev/null 2>&1 || { echo 'timeout not found: refusing an unbounded Vulkan probe' >&2; exit 2; }
# vulkaninfo prints every GPU in one report: the block of GPU<dev> runs from its "GPU<dev>:" header to the next one
all=$(LC_ALL=C timeout --kill-after=5 30 vulkaninfo 2>/dev/null); probe=$?
if [ "$probe" -ne 0 ]; then
    if [ "$probe" -eq 124 ]; then echo 'Vulkan probe unavailable: vulkaninfo timed out after 30 seconds' >&2
    else printf 'Vulkan probe unavailable: vulkaninfo exited %s\n' "$probe" >&2; fi
    exit 2
fi
[ -n "$all" ] || { echo 'Vulkan probe unavailable: vulkaninfo printed nothing' >&2; exit 2; }
# Shell printf can report EPIPE when grep -q/-m1 or awk exits before a large report is written.
# Retain the first match / match status while always draining the complete input.
first_match() { LC_ALL=C awk 'BEGIN{pattern=ARGV[1];ARGV[1]=""} !found && $0 ~ pattern {print;found=1}' "$1"; }
any_match() { LC_ALL=C awk 'BEGIN{pattern=ARGV[1];ARGV[1]=""} $0 ~ pattern {found=1} END{exit !found}' "$1"; }
echo "== Vulkan devices"
list="$(printf '%s\n' "$all" | awk '/^GPU[0-9]+:$/{gpu=substr($0,4,length($0)-4)} gpu!="" && /^[ \t]*deviceType/{t=$NF} gpu!="" && /^[ \t]*deviceName/{sub(/^[^=]*= */,""); print gpu "\t" t "\t" $0; gpu=""}')"
printf '%s\n' "$list" | awk -F'\t' '{printf "  GPU%s  %-34s %s\n", $1, $2, $3}'
[ -n "$list" ] || { echo 'Vulkan probe unavailable: no parseable GPU blocks' >&2; exit 2; }
if [ $# -ge 1 ]; then dev="$1"; why="chosen on the command line"
elif [ -n "${FGO_VK_DEVICE:-}" ]; then
    # vk_backend.cpp uses atoi for a digit-leading selection and strstr for a name; later matches replace earlier ones.
    dev=$(printf '%s\n' "$list" | awk -F'\t' -v want="$FGO_VK_DEVICE" '(want ~ /^[0-9]/ && $1==(want+0)) || index($3,want)>0 {pick=$1;found=1} END{if(found)print pick}')
    [ -n "$dev" ] || { echo 'FGO_VK_DEVICE names no device in the report' >&2; exit 2; }
    why='selected by FGO_VK_DEVICE (same matching rule as the renderer)'
else
    dev="$(printf '%s\n' "$list" | awk -F'\t' '!found && $2 ~ /DISCRETE_GPU/ {print $1;found=1}')"; why="the first discrete GPU (the renderer's default)"
    [ -n "$dev" ] || { dev="$(printf '%s\n' "$list" | awk -F'\t' 'NR==1{print $1}')"; why="no discrete GPU: the first device (the renderer's default)"; }
fi
echo "checking GPU$dev: $why"
echo
info="$(printf '%s\n' "$all" | awk -v want="GPU$dev:" '/^GPU[0-9]+:$/{inside=($0==want)} inside')"
[ -n "$info" ] || { echo "no GPU$dev in the vulkaninfo report"; exit 2; }
# instance extensions (surface types) are listed before the GPU blocks
instance="$(printf '%s\n' "$all" | awk '/^GPU[0-9]+:$/{past_instance=1} !past_instance {print}')"
echo "== device"
printf '%s\n' "$info" | first_match '^[[:space:]]*deviceName'
printf '%s\n' "$info" | first_match '^[[:space:]]*(driverName|driverID)'
printf '%s\n' "$info" | first_match '^[[:space:]]*apiVersion'
printf '%s\n' "$info" | first_match '^[[:space:]]*driverInfo'
missing=0
api=$(printf '%s\n' "$info" | awk -F= '!found && /^[[:space:]]*apiVersion[[:space:]]*=/ {gsub(/^[[:space:]]*/,"",$2);split($2,a,/ /);print a[1];found=1}')
if ! printf '%s\n' "$api" | any_match '^[0-9]+\.[0-9]+\.[0-9]+$'; then echo 'Vulkan probe unavailable: selected GPU has no parseable API version' >&2; exit 2; fi
if printf '%s\n' "$api" | awk -F. '{ok=($1>1 || ($1==1 && $2>=3))} END{exit !ok}'; then echo '  ok        Vulkan_API_1_3'
else echo '  MISSING   Vulkan_API_1_3 (required)'; missing=$((missing+1)); fi
feature() { # name required(1)/optional(0)
    if printf '%s\n' "$info" | any_match "^[[:space:]]*$1[[:space:]]*=[[:space:]]*(true|1)([[:space:]]|$)"; then printf '  ok        %s\n' "$1"
    elif [ "$2" = 1 ]; then printf '  MISSING   %s (required)\n' "$1"; missing=$((missing+1))
    else printf '  absent    %s (optional: a fallback path is used)\n' "$1"; fi
}
extension() {
    if printf '%s\n' "$info" | any_match "^[[:space:]]*$1[[:space:]]*:"; then printf '  ok        %s\n' "$1"
    elif [ "$2" = 1 ]; then printf '  MISSING   %s (required)\n' "$1"; missing=$((missing+1))
    else printf '  absent    %s (optional)\n' "$1"; fi
}
echo "== required features (Vulkan 1.0 to 1.3 core)"
for f in textureCompressionBC geometryShader tessellationShader shaderInt64 samplerAnisotropy independentBlend \
         fragmentStoresAndAtomics vertexPipelineStoresAndAtomics shaderStorageImageWriteWithoutFormat shaderClipDistance \
         imageCubeArray shaderImageGatherExtended shaderDrawParameters bufferDeviceAddress timelineSemaphore \
         runtimeDescriptorArray descriptorBindingPartiallyBound descriptorBindingSampledImageUpdateAfterBind \
         shaderSampledImageArrayNonUniformIndexing hostQueryReset uniformBufferStandardLayout dynamicRendering synchronization2; do
    feature "$f" 1
done
echo "== required extensions"
extension VK_KHR_swapchain 1
echo "== optional features / extensions (used when present)"
for f in extendedDynamicState3ColorBlendEnable extendedDynamicState3ColorBlendEquation extendedDynamicState3ColorWriteMask \
         customBorderColors shaderBufferFloat32AtomicAdd shaderSharedFloat32AtomicAdd indexTypeUint8 maintenance5 depthBounds; do
    feature "$f" 0
done
for e in VK_EXT_extended_dynamic_state3 VK_EXT_custom_border_color VK_EXT_shader_atomic_float VK_EXT_index_type_uint8 \
         VK_KHR_maintenance5 VK_EXT_memory_budget; do
    extension "$e" 0
done
echo '== surface (current packaged SDL3: X11 / XWayland; native Wayland is not compiled in)'
if printf '%s\n' "$instance" | any_match '^[[:space:]]*VK_KHR_surface[[:space:]]*:'; then echo '  ok        VK_KHR_surface'
else echo '  MISSING   VK_KHR_surface (required)'; missing=$((missing+1)); fi
if printf '%s\n' "$instance" | any_match '^[[:space:]]*VK_KHR_(xlib|xcb)_surface[[:space:]]*:'; then echo '  ok        X11_surface_extension'
else echo '  MISSING   X11_surface_extension (VK_KHR_xlib_surface or VK_KHR_xcb_surface required)'; missing=$((missing+1)); fi
echo 'Extension/feature presence does not verify a display, window surface, presentation queue or original rendering.'
echo
if [ "$missing" = 0 ]; then echo "RESULT: every required feature is present on device $dev"; exit 0
else echo "RESULT: $missing required feature(s) missing on device $dev"; exit 1; fi
