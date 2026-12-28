#!/bin/sh
# The recompiler (apps/recomp-rs) with the project's own toolchain: sh scripts/build-recomp-rs.sh [cargo args]
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh" # where things are on this PC
DEPS=$(cd "${FGO_DEPS:-$ROOT/build/deps}" && pwd)
export RUSTUP_HOME="$(cygpath -m "$DEPS/rust/rustup")" CARGO_HOME="$(cygpath -m "$DEPS/rust/cargo")" CARGO_TARGET_DIR="$(cygpath -m "$ROOT/build/recomp-rs")"
# The SLEIGH sources test this name, not _WIN32.
export CXXFLAGS_x86_64_pc_windows_msvc="-D_WINDOWS -EHsc -Wno-c++11-narrowing"
# clang-cl, because MSVC reads the bridge headers twice through the build script's directory link.
export CXX_x86_64_pc_windows_msvc="C:/Program Files/LLVM/bin/clang-cl.exe"
cd "$ROOT/apps/recomp-rs"
[ $# -gt 0 ] || set -- build --release
exec "$DEPS/rust/cargo/bin/cargo.exe" "$@"
