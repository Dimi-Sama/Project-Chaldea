#!/bin/sh
# Generates the Vulkan shader permutation headers of AMD FidelityFX FSR 2.2.1 with the SDK's own compiler, exactly as its
# src/ffx-fsr2-api/vk/CMakeLists.txt does (same base, Vulkan and permutation arguments), without configuring the SDK's
# CMake project (which also needs a Vulkan SDK only to link a library this project does not use).
#   fsr2_build_shaders.sh <FidelityFX-FSR2-2.2.1 source root> <output directory>
# The headers contain SPIR-V only; the same output serves the Windows and the Linux builds (FGO_FSR2_ROOT layout:
# <root>/src/ffx-fsr2-api and <root>/generated/vk). Windows host: FidelityFX_SC.exe ships in the SDK's tools/sc.
# The SDK compiler hands its temporary files to glslangValidator by path and loses paths that contain a space (this
# project's root has one): it is run with TMP/TEMP and every argument free of spaces (relative to its working directory).
set -eu
src=$1; out=$2
mkdir -p "$out"
out=$(cd "$out" && pwd); api=$(cd "$src/src/ffx-fsr2-api" && pwd); tools=$(cd "$src/tools/sc" && pwd)
rel=$(python -c "import os,sys;print(os.path.relpath(sys.argv[1],sys.argv[2]).replace(os.sep,'/'))" "$(cygpath -w "$out")" "$(cygpath -w "$api")")
tmp=${FSR2_SC_TMP:-C:/fsr2-sc-tmp}; mkdir -p "$tmp"
export TMP="$tmp" TEMP="$tmp"
base="-reflection -deps=gcc -DFFX_GPU=1 -DFFX_FSR2_OPTION_UPSAMPLE_SAMPLERS_USE_DATA_HALF=0 -DFFX_FSR2_OPTION_ACCUMULATE_SAMPLERS_USE_DATA_HALF=0 -DFFX_FSR2_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF=1 -DFFX_FSR2_OPTION_POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF=0 -DFFX_FSR2_OPTION_UPSAMPLE_USE_LANCZOS_TYPE=2"
vk="-compiler=glslang -e main --target-env vulkan1.1 -S comp -Os -DFFX_GLSL=1"
perm="-DFFX_FSR2_OPTION_REPROJECT_USE_LANCZOS_TYPE={0,1} -DFFX_FSR2_OPTION_HDR_COLOR_INPUT={0,1} -DFFX_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS={0,1} -DFFX_FSR2_OPTION_JITTERED_MOTION_VECTORS={0,1} -DFFX_FSR2_OPTION_INVERTED_DEPTH={0,1} -DFFX_FSR2_OPTION_APPLY_SHARPENING={0,1}"
for pass in tcr_autogen autogen_reactive accumulate compute_luminance_pyramid depth_clip lock reconstruct_previous_depth rcas; do
  name="ffx_fsr2_${pass}_pass"
  if [ "$pass" = compute_luminance_pyramid ]; then half="-DFFX_HALF=0"; else half="-DFFX_HALF={0,1}"; fi
  echo "FSR2 shader $name"
  # shellcheck disable=SC2086
  (cd "$api" && PATH="$tools:$PATH" "$tools/FidelityFX_SC.exe" $base $vk $perm $half "-name=$name" "-Ivk/shaders" "-output=$rel" "shaders/$name.glsl") \
    >"$out/$name.log" 2>&1 || { tail -20 "$out/$name.log"; exit 1; }
done
ls -la "$out"
