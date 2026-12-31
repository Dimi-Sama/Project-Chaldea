# Building

Nothing here needs the game. The result is the launcher, the recompiler and the runtime; the player's game is recompiled by the
launcher ([RECOMPILE.md](RECOMPILE.md)).

## Windows

You need Visual Studio 2022 Build Tools (C++, with its CMake and Ninja), LLVM 18 or later (`clang-cl`), Git for Windows and
Python 3. The other parts are looked for in `build/deps`, or where `FGO_DEPS` says:

| In `build/deps` | What | How |
| --- | --- | --- |
| `rust/rustup`, `rust/cargo` | Rust, stable, with the `x86_64-pc-windows-msvc` target | rustup with `RUSTUP_HOME` and `CARGO_HOME` set to them |
| `headers-1.3.290/Vulkan-Headers-…/include` | Vulkan headers | KhronosGroup/Vulkan-Headers, the commit in `scripts/qa/build-player.cmd` |
| `glslang-16.6.0` | glslang, static, with its program | KhronosGroup/glslang |
| `SDL3-3.4.18/install-full` | SDL3, static | `sh scripts/fetch-sdl3.sh full` |
| `fidelityfx-fsr1` | FSR 1 headers | `sh scripts/fetch-fsr1.sh` |
| `fidelityfx-fsr2`, `fidelityfx-sdk-2.4.0` | FSR 2 and later | AMD's own releases |
| `vulkan-headers-1.4.354` | newer Vulkan headers, for the FSR 4 module of Linux (`modules/fsr4`) only | KhronosGroup/Vulkan-Headers, v1.4.354 |
| `nvidia-dlss-310.9.16` | DLSS SDK, for the DLSS module (`modules/dlss`) only; without it the game is built without DLSS | NVIDIA's own release |

`sh scripts/ci/deps.sh` fetches and builds all of it (Rust too), checked against fixed SHA-256 sums; LLVM and Visual Studio are yours to
install. GitHub builds the versions with the same script. Then:

```
scripts\qa\build-player.cmd -j 8              the runtime and its tests, build\player-windows
sh scripts/build-recomp-rs.sh                 the recompiler
sh scripts/build-launcher-rs.sh windows       the launcher
ctest --test-dir build/player-windows -j 8    the tests (some need a Vulkan device)
sh scripts/build-recomp-rs.sh test --release  the recompiler's tests: a small program goes the whole way
sh scripts/build-launcher-rs.sh test          the launcher's tests
```

The folder that a player gets is made from a build that names no directory of your computer:

```
set FGO_RELEASE=1
scripts\qa\build-player.cmd -j 8              build\release-windows
sh scripts/package-windows-rs.sh <folder>
```

## Linux

It is built from Windows with the same LLVM, against a Debian 11 sysroot, so that it runs on older systems:
`scripts/linux/fetch-sysroot.sh`, `build-sdl3.sh` and `build-glslang.sh` prepare that; then

```
PLAYER=1 sh scripts/qa/build-linux.sh         the runtime, build/player-linux
sh scripts/build-launcher-rs.sh linux         the launcher
sh scripts/linux/package.sh                   the archive that a player gets
sh scripts/linux/appimage.sh <archive> <out>  the same as one AppImage
```

## The PS5 kit

It holds the PS5 program without the game; the player's PC adds that ([PS5.md](PS5.md), `apps/recomp-rs/src/console.rs`). You need the
Windows build above, Ubuntu (below Windows is enough) with LLVM 18, and there PS5_Vulkan, PS5_Mesa, PS5_PayloadSDK and PS5_VulkanTemplate
by mihawk-99 side by side, at the versions in `scripts/package-ps5.sh`. In PS5_Vulkan run `tools/setup-native-dependencies.sh`,
`tools/build-radv.sh release` and `tools/rebuild-libc.sh`; in PS5_VulkanTemplate `ps5/tools/setup-sdk.sh`. Put the SDK's `target` folder
in `build/ps5kit/ps5-payload-sdk`, and a glslang built with `cmake/ps5-prospero.cmake` in `build/ps5kit/glslang`. Then:

```
sh scripts/ps5/build-rust.sh                  the Rust part (Rust stable with rust-src, PS5_RUSTUP_HOME)
sh scripts/ps5/build.sh                       the C and C++ part
scripts/ps5/kit.sh <PS5_Vulkan> <SDK> <kit>   in Ubuntu: everything linked but the game
sh scripts/ps5/tool.sh <PS5_Vulkan>/tooling/native <zlib source> <kit>/ps5-native-tool.exe
sh scripts/package-ps5.sh <kit> <folder>      the kit that a player gets
```

## Paths of one PC

`scripts/qa/local.cmd` and `scripts/qa/local.sh` are not in Git. If they are there, the scripts read them: `FGO_DEPS`, and
`OPTIONS` for more options of CMake. `FGO_OWN_GAMES` is a directory of games that the program must leave alone, except
`fgo-arcade/work` in it: useful when you keep an untouched copy of the game beside the one you try things with.

## Rust and C

With `FGO_CARGO` set (as the scripts do) the modules in `src/runtime-rs` replace the C and C++ files of the same names, which are
then only what the tests compare them with. The table in `src/runtime-rs/README.md` says which.
