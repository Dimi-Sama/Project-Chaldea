#!/bin/sh
# The Rust launcher and fgo-profiles (apps/launcher-rs) with the project's own toolchain in build/deps/rust (nothing in the user's PATH).
#   sh scripts/build-launcher-rs.sh windows [cargo args]   -> build/launcher-rs/release/fgo-launcher-rs.exe
#   sh scripts/build-launcher-rs.sh linux   [cargo args]   -> build/launcher-rs/x86_64-unknown-linux-gnu/release/fgo-launcher-rs
#   sh scripts/build-launcher-rs.sh test    [cargo args]
# Linux is cross-compiled from Windows with LLVM against the pinned sysroot; on a Linux machine plain `cargo build` works.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
W() { cygpath -m "$1"; }
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS="${FGO_DEPS:-$ROOT/build/deps}"
DEPS=$(cd "$DEPS" && pwd)
export RUSTUP_HOME="$(W "$DEPS/rust/rustup")" CARGO_HOME="$(W "$DEPS/rust/cargo")" CARGO_TARGET_DIR="$(W "$ROOT/build/launcher-rs")"
PATH="$DEPS/rust/cargo/bin:$PATH"
# messages of a crash name source files: without where they are on this computer
s=$(printf '\037')
export CARGO_ENCODED_RUSTFLAGS="--remap-path-prefix=$(W "$ROOT")=.${s}--remap-path-prefix=$CARGO_HOME=cargo${s}--remap-path-prefix=$RUSTUP_HOME=rustup"
what=${1:-windows}; [ $# -gt 0 ] && shift
# C++ parts: the recompiler (see build-recomp-rs.sh) and unrar, whose AES code needs the last two flags with clang
export CXX_x86_64_pc_windows_msvc="C:/Program Files/LLVM/bin/clang-cl.exe" CXXFLAGS_x86_64_pc_windows_msvc="-D_WINDOWS -EHsc -Wno-c++11-narrowing -msse4.1 -maes"
cd "$ROOT/apps/launcher-rs"
case $what in
  windows) cargo build --locked --release --bin fgo-launcher-rs --bin fgo-profiles --bin chaldea-ps5 "$@" ;;
  test)
    cargo test --locked "$@" ;;
  linux)
    SYSROOT="$(W "$DEPS/linux-sysroot-bullseye-amd64")"
    mkdir -p "$ROOT/build/launcher-rs"
    export PKG_CONFIG_ALLOW_CROSS=1 PKG_CONFIG="$(W "$ROOT/build/launcher-rs")/pkg-config.cmd"
    # Only libudev is asked for, and it is in the sysroot's default directory (a -L with this path's spaces breaks the link).
    printf '@echo off\r\necho %%* | findstr libudev >nul || exit /b 1\r\nif "%%1"=="--modversion" (echo 247) else (echo -ludev)\r\n' > "$ROOT/build/launcher-rs/pkg-config.cmd"
    # C parts of the TLS library (ring)
    export CC_x86_64_unknown_linux_gnu="C:/Program Files/LLVM/bin/clang.exe" AR_x86_64_unknown_linux_gnu="C:/Program Files/LLVM/bin/llvm-ar.exe"
    export CC_SHELL_ESCAPED_FLAGS=1 CFLAGS_x86_64_unknown_linux_gnu="--target=x86_64-linux-gnu '--sysroot=$SYSROOT'"
    export CXX_x86_64_unknown_linux_gnu="C:/Program Files/LLVM/bin/clang++.exe" CXXFLAGS_x86_64_unknown_linux_gnu="--target=x86_64-linux-gnu '--sysroot=$SYSROOT' -msse4.1 -maes -stdlib=libstdc++ -I'$(W "$ROOT/build/launcher-rs")/linux-stubs' -include fgo-isnt.h"
    # unrar's build script adds isnt.cpp (the Windows version check, not called on Linux) and two Windows libraries when it
    # runs on Windows, whatever the target: just enough for the file to compile, and empty libraries
    stubs="$ROOT/build/launcher-rs/linux-stubs"; mkdir -p "$stubs"
    : > "$stubs/wbemidl.h"
    printf '%s\n' '#pragma once' 'typedef unsigned int DWORD;' '#define VER_PLATFORM_WIN32_NT 2' \
      'struct OSVERSIONINFO { DWORD dwOSVersionInfoSize, dwMajorVersion, dwMinorVersion, dwBuildNumber; int dwPlatformId; };' \
      'static inline void GetVersionEx(OSVERSIONINFO *v) { *v = OSVERSIONINFO(); }' > "$stubs/fgo-isnt.h"
    for l in powrprof shell32; do [ -f "$stubs/lib$l.a" ] || "C:/Program Files/LLVM/bin/llvm-ar.exe" rcs "$(W "$stubs")/lib$l.a"; done
    export CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER="C:/Program Files/LLVM/bin/clang.exe"
    # the sysroot path has spaces: the encoded form separates arguments with 0x1f
    export CARGO_ENCODED_RUSTFLAGS="$CARGO_ENCODED_RUSTFLAGS${s}-Clink-arg=--target=x86_64-linux-gnu${s}-Clink-arg=--sysroot=$SYSROOT${s}-Clink-arg=-fuse-ld=lld${s}-Clink-arg=-L$(W "$stubs")"
    cargo build --locked --release --target x86_64-unknown-linux-gnu --bin fgo-launcher-rs --bin fgo-profiles --bin chaldea-ps5 "$@" ;;
  *) echo "usage: build-launcher-rs.sh windows|linux|test"; exit 2 ;;
esac
