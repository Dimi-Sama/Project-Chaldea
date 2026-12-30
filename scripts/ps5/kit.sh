#!/usr/bin/env bash
# kit.sh VULKAN SDK OUT: everything of the PlayStation 5 title except the game, linked as far as possible, in OUT (the package's share/ps5).
# On Linux, or in Ubuntu below Windows, after build.sh. The launcher adds the player's own game on their PC (apps/recomp-rs/src/console.rs).
# VULKAN is a checkout of PS5_Vulkan after its tools/setup-native-dependencies.sh, tools/build-radv.sh release and tools/rebuild-libc.sh; SDK the kit
# that ps5/tools/setup-sdk.sh of PS5_VulkanTemplate installs. Nothing in them is changed.
set -euo pipefail
[ $# = 3 ] || { sed -n 2,6p "$0"; exit 2; }
vulkan=$(realpath "$1"); sdk=$(realpath "$2"); out=$(realpath -m "$3"); top=$(realpath "$(dirname "$0")/../..")
radv=$vulkan/.deps/native/radv-release; native=$vulkan/tooling/native; tool=$vulkan/build/runtime-shim/ps5-native-tool
rust=$top/build/rust-ps5/x86_64-unknown-freebsd/release/libfgo_runtime_rs.a; glslang=$top/build/ps5kit/glslang/lib
for f in "$radv/lib/libvulkan_radeon.ps5.a" "$tool" "$vulkan/runtime/libc.prx" "$sdk/bin/prospero-lld" "$rust" "$top/build/ps5/libfgo_program.a"; do
  [ -e "$f" ] || { echo "missing: $f" >&2; exit 2; }
done
[ ! -e "$out" ] || { echo "$out exists" >&2; exit 2; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$out/stubs"
cc() { PS5_PAYLOAD_SDK="$sdk" sh "$vulkan/tooling/prospero-clang18" "$@"; }
cc -std=c++20 -O2 -fno-exceptions -fno-rtti -c "$native/app_crt.cpp" -o "$out/app_crt.o"
# Rust's calls that need another form go through ps5_system.c and ps5_main.c, which say why.
names=()
for f in stat lstat fstat fstatat readdir write writev; do names+=("--redefine-sym=$f=fgo_ps5_rust_$f"); done
for f in create join detach; do names+=("--redefine-sym=pthread_$f=fgo_ps5_thread_$f"); done
for f in dlopen dlsym dlclose dlerror dlinfo dladdr realpath; do names+=("--redefine-sym=$f=fgo_ps5_$f"); done
llvm-objcopy "${names[@]}" --redefine-sym=pthread_setname_np=fgo_ps5_thread_setname "$rust" "$work/rust.a"
# Only what `main` reaches. The driver has to stay whole, so this is not left to the last link. The game's one entry, fgo_game_module_open, stays open; the last three are all that it needs from here.
"$sdk/bin/ld.lld" -m elf_x86_64 -r --gc-sections -e main -u main -u pathconf -u fgo_ps4_mmap -u fgo_ps4_munmap -u fgo_ps4_vm_touch -u __divti3 -u __modti3 -u __udivti3 -o "$work/program.o" --start-group "$top"/build/ps5/*.a "$work/rust.a" "$glslang"/*.a --end-group
# Large blocks get their memory at the first access (ps5_lazy.c).
names=()
for f in malloc calloc realloc free posix_memalign aligned_alloc malloc_usable_size read pread readv write pwrite writev fread fwrite; do
  names+=("--redefine-sym=$f=fgo_ps5_$f")
done
llvm-objcopy --strip-debug "${names[@]}" "$work/program.o" "$work/program-small.o" # not into $out itself: below Windows its permissions cannot be set
cp "$work/program-small.o" "$out/program.o"
cc -std=c11 -O2 -Wall -Werror -fPIC -c "$top/src/platform/ps5/ps5_lazy.c" -o "$out/lazy.o"
# The driver calls a library that the SDK has no stub for.
for l in libSceAgc:agc_canary_link_stub libSceAgcDriver:agc_driver_canary_link_stub; do
  cc -std=c11 -O2 -fPIC -c "$vulkan/vendor/ps5/sdk/stubs/${l#*:}.c" -o "$work/stub.o"
  "$sdk/bin/prospero-lld" --shared -soname "${l%:*}.prx" -o "$out/${l%:*}.so" "$work/stub.o"
done
cp "$sdk"/target/lib/*.so "$out/stubs/"
cp "$sdk/target/lib/libpthread.a" "$out/" # libc++ asks for it by name
# The recipe writes a list into the folder it is given: a folder of ours.
mkdir "$work/root"; ln -s "$vulkan/tooling" "$work/root/tooling"
# shellcheck source=/dev/null
source "$vulkan/tools/radv-link.sh"
radv_link_recipe "$work/root" "$sdk" "$radv/lib/libvulkan_radeon.ps5.a"
sed 's/^    local:/    local:\n        pathconf;/' "$work/root/build/radv-platform-local.map" > "$out/local.map" # ours, for libc++; seen from outside it would be refused
cp "$native/app-symbols.map" "$native/ps5-pie.ld" "$vulkan/tooling/psbc/ps5-pie-unwind.ld" "$out/"
llvm-objcopy --strip-debug "$radv/lib/libvulkan_radeon.ps5.a" "$work/libvulkan_radeon.ps5.a"
cp "$work/libvulkan_radeon.ps5.a" "$out/"
# The last link, as a list of options that names everything from inside this folder; game.o and the result are the only things from elsewhere.
{
  printf '%s\n' -m elf_x86_64 -pie -z max-page-size=0x4000 -mllvm -emulated-tls --hash-style=gnu --eh-frame-hdr --no-dynamic-linker --exclude-libs=ALL -e _start -T ps5-pie-unwind.ld -L .
  skip=
  for f in "${radv_link_flags[@]}"; do
    if [ -n "$skip" ]; then skip=; continue; fi
    if [ "$f" = --version-script ]; then skip=1; continue; fi
    printf '%s\n' "$f"
  done
  printf '%s\n' --version-script local.map --version-script app-symbols.map app_crt.o program.o
} > "$out/link.txt"
# The game comes between the two lists: before the libraries, or it would take a function of its own from the system's.
{
  printf '%s\n' lazy.o libSceAgc.so libSceAgcDriver.so
  skip=
  for f in "${radv_link_inputs[@]}"; do
    case $f in
      -L) skip=1 ;;
      -*) printf '%s\n' "$f" ;;
      *) if [ -n "$skip" ]; then skip=; else
           [ -e "$out/$(basename "$f")" ] || cp "$f" "$out/"
           basename "$f"
         fi ;;
    esac
  done
  printf '%s\n' --as-needed
  (cd "$out" && printf '%s\n' stubs/*.so)
} > "$out/link-end.txt"
# A trial with an empty game shows what the console would refuse.
printf 'void *fgo_game_module_open(void) { return 0; }\n' > "$work/none.c"
cc -std=c11 -O2 -fPIC -c "$work/none.c" -o "$work/none.o"
(cd "$out" && "$(llvm-config --bindir 2>/dev/null || echo /usr/lib/llvm-18/bin)/ld.lld" @link.txt "$work/none.o" @link-end.txt -o "$work/title.elf")
# What only these two libraries offer is missing in a title, and calling it would jump to address 0.
missing=$(comm -23 <("$sdk/bin/llvm-nm" -D --undefined-only "$work/title.elf" | awk '$1 == "U" { sub(/@.*/, "", $2); print $2 }' | sort -u) \
  <(for l in "$out"/stubs/*.so "$out"/*.so; do
      case ${l##*/} in libkernel_sys.so | libScePosixForWebKit.so) continue ;; esac
      "$sdk/bin/llvm-nm" -D --defined-only "$l" 2>/dev/null | awk '{ print $NF }'
    done | sort -u))
[ -z "$missing" ] || { echo "not on the console: ${missing//$'\n'/ }" >&2; exit 1; }
shown=$("$sdk/bin/llvm-nm" -D --defined-only "$work/title.elf" | awk '$NF != "_start" { print $NF }')
[ -z "$shown" ] || { echo "seen from outside: ${shown//$'\n'/ }" >&2; exit 1; }
"$tool" link --in "$work/title.elf" --out "$work/eboot.elf" --stub-dir "$out/stubs" --stub "$out/libSceAgc.so" --stub "$out/libSceAgcDriver.so" --module-sdk 0x02000009 --companion-sdk 0x08050001 --file-name eboot.elf
title=$top/src/platform/ps5/title
mkdir -p "$out/title/sce_sys" "$out/title/sce_module"
cp "$title/param.json" "$title/icon0.png" "$out/title/sce_sys/"
cp "$vulkan/runtime/libc.prx" "$out/title/sce_module/"
du -sh "$out"
