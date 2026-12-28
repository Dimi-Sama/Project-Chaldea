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
| `nvidia-dlss-310.9.16` | DLSS SDK | NVIDIA's own release |

Then:

```
scripts\qa\build-player.cmd -j 8              the runtime, build\player-windows\runtime-diagnostic-boot.exe
sh scripts/build-recomp-rs.sh                 the recompiler
sh scripts/build-launcher-rs.sh windows       the launcher
sh scripts/package-windows-rs.sh <folder>     all of it as the folder that a player gets
ctest --test-dir build/player-windows -j 8    the tests (some need a Vulkan device)
```

Three tests of an old experimental renderer, which the program does not use, are known to fail: `guest_vk_owned_depth_draw`,
`guest_vk_owned_indexed` and `guest_vk_owned_sync`.

## Linux

It is built from Windows with the same LLVM, against a Debian 11 sysroot, so that it runs on older systems:
`scripts/linux/fetch-sysroot.sh`, `build-sdl3.sh` and `build-glslang.sh` prepare that; then

```
PLAYER=1 sh scripts/qa/build-linux.sh         the runtime, build/player-linux
sh scripts/build-launcher-rs.sh linux         the launcher
sh scripts/linux/package.sh                   the archive that a player gets
```

## Paths of one PC

`scripts/qa/local.cmd` and `scripts/qa/local.sh` are not in Git. If they are there, the scripts read them: `FGO_DEPS`, and
`OPTIONS` for more options of CMake. `FGO_OWN_GAMES` is a directory of games that the program must leave alone, except
`fgo-arcade/work` in it: useful when you keep an untouched copy of the game beside the one you try things with.

## Rust and C

With `FGO_CARGO` set (as the scripts do) the modules in `src/runtime-rs` replace the C and C++ files of the same names, which are
then only what the tests compare them with. The table in `src/runtime-rs/README.md` says which.
