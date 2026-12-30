#!/bin/sh
# The Rust part (src/runtime-rs) for a PlayStation 5: sh scripts/ps5/build-rust.sh. FreeBSD is the console's nearest relative; its standard library is built along.
# Needs a stable toolchain with rust-src: PS5_RUSTUP_HOME, and CARGO_HOME for the crates.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd); W() { cygpath -m "$1"; }
[ ! -f "$ROOT/scripts/qa/local.sh" ] || . "$ROOT/scripts/qa/local.sh"
FGO_DEPS="${FGO_DEPS:-$ROOT/build/deps}"
export RUSTUP_HOME="${PS5_RUSTUP_HOME:-$(W "$FGO_DEPS/rust/rustup")}" CARGO_HOME="$(W "$FGO_DEPS/rust/cargo")" CARGO_TARGET_DIR="$(W "$ROOT/build/rust-ps5")" RUSTC_BOOTSTRAP=1
bin="$RUSTUP_HOME/toolchains/stable-x86_64-pc-windows-msvc/bin"
export RUSTC="$bin/rustc.exe" FGO_OWN_GAMES= FGO_CHECKOUT=/app0
s=$(printf '\037')
export CARGO_ENCODED_RUSTFLAGS="-Ztls-model=emulated${s}-Crelocation-model=pic${s}-Ctarget-cpu=znver2${s}-Cforce-frame-pointers=yes${s}--cfg=fgo_ps5${s}--check-cfg=cfg(fgo_ps5)${s}--remap-path-prefix=$(W "$ROOT")=.${s}--remap-path-prefix=$CARGO_HOME=cargo${s}--remap-path-prefix=$RUSTUP_HOME=rustup"
cd "$ROOT/src/runtime-rs"
exec "$(cygpath -u "$bin")/cargo.exe" build -j 6 --release --locked --features engine,ps5 -Z build-std=std,panic_abort --target x86_64-unknown-freebsd
