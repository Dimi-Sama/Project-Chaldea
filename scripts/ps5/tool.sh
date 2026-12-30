#!/bin/sh
# The program that turns a linked title into the console's form, for Windows: sh scripts/ps5/tool.sh <tooling/native of PS5_Vulkan> <zlib source> <out.exe>
# (native_app_builder.cpp, GPL-3.0-or-later, unchanged). The manifest makes names with accents work.
set -eu
src=$1; zlib=$2; out=$3; CLANG="${FGO_LLVM:-/c/Program Files/LLVM}/bin/clang.exe"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
for f in adler32 crc32 deflate trees zutil inflate inftrees inffast compress uncompr; do "$CLANG" -O2 -w -fms-runtime-lib=static -c "$zlib/$f.c" -o "$work/$f.o"; done
printf '%s' '<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0"><application><windowsSettings><activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage></windowsSettings></application></assembly>' > "$work/utf8.manifest"
"${CLANG%clang.exe}clang++.exe" -std=c++20 -O2 -fms-runtime-lib=static -D_CRT_SECURE_NO_WARNINGS -I"$zlib" "$src/native_app_builder.cpp" "$src/self_container.cpp" "$src/elf_object.cpp" "$src/sce_module_writer.cpp" \
  "$work"/*.o -o "$out" -fuse-ld=lld -Wl,-manifest:embed "-Wl,-manifestinput:$(cygpath -m "$work/utf8.manifest")" -Wl,-Brepro
