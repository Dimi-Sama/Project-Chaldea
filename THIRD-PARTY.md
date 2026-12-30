# Licences

Project Chaldea is free software: you can redistribute it and change it under the terms of the GNU General Public License,
version 3 only ([LICENSE](LICENSE)). It comes without any warranty.

## Additional permission under section 7 of the GPL, version 3

If you change this program, or any covered work, by linking or combining it with the NVIDIA DLSS SDK (NGX), with the binary
libraries of the AMD FSR SDK (`amd_fidelityfx_*`) or with the unRAR library, or with changed versions of them, which hold parts
covered by their own licences, the licensors of this program give you the additional permission to convey the resulting work.

## The DLSS module

`modules/dlss` is a program of its own, under the MIT licence ([modules/dlss/LICENSE](modules/dlss/LICENSE)), not the GPL. It is
the only part that is linked with NVIDIA's code. The game's program loads it when it is there and works without it.

## The FSR 4 module for Linux

`modules/fsr4` is fsr4up-vk by auz466 (github.com/auz466/fsr4up-vk, commit bef0104), under the MIT licence
([modules/fsr4/LICENSE](modules/fsr4/LICENSE)), as a library of its own. AMD has no Linux version of FSR 4: this runs AMD's own
shaders through Vulkan. They are in neither the repository nor the package; the launcher takes them out of AMD's DLL, which it
downloads from AMD, on the player's computer. It is not AMD's, and AMD does not support it.

## Downloaded by the launcher, in no package

When a player chooses them (or during the setup under another launcher), these files are fetched from their makers' official
GitHub repositories, at one fixed version, and kept only when their SHA-256 is the expected one. They are not under this
project's licence, and nothing here gives any right to them.

| What | From | Licence |
| --- | --- | --- |
| NVIDIA DLSS runtime 310.9.16 (`nvngx_dlss.dll`, `libnvidia-ngx-dlss.so`) | github.com/NVIDIA/DLSS | NVIDIA RTX SDKs licence |
| AMD FSR SDK 2.4.0 (`amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`); on Linux only the second, for its data | github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK | MIT (these two files are in the MIT list of the SDK's `docs/license.md`) |
| FGOAC scooby, the English text | github.com/githubuser420x/FGOAC-scooby | its authors' |

NVIDIA, NVIDIA DLSS, NVIDIA NGX and RTX are trademarks of NVIDIA Corporation. AMD, FidelityFX and FSR are trademarks of Advanced
Micro Devices, Inc.

## In this repository

| What | Where | Licence |
| --- | --- | --- |
| Ghidra's SLEIGH description of x86-64 | `apps/recomp-rs/sleigh` | Apache 2.0, `LICENSE-ghidra.txt` beside it |
| GNU Unifont glyphs, as a table | `src/runtime/overlay/ui_font.inc` | SIL Open Font License 1.1, `LICENSE-UNIFONT-OFL.txt` beside it |

## Used to build it, or in the programs that are built

| What | Licence |
| --- | --- |
| SDL 3 | zlib |
| glslang | BSD and others, its `LICENSE.txt` |
| Vulkan headers | Apache 2.0 or MIT |
| AMD FidelityFX FSR 1 and FSR 2, and the headers of the FSR SDK | MIT |
| NVIDIA DLSS SDK (headers and the NGX library), in the DLSS module only | NVIDIA's own licence; not free software |
| LLVM / clang, with which the player's PC compiles the game | Apache 2.0 with LLVM exceptions |
| Microsoft Visual C++ runtime (`msvcp140.dll`, `vcruntime140*.dll`), beside the Windows programs | Microsoft's own terms, as a part of Visual Studio that may be given out |
| unRAR, for rar archives | its own licence: free to use, but not to make a rar compressor |
| In the PS5 kit only: parts of PS5_Vulkan, PS5_PayloadSDK (mihawk-99) and of the PS5 payload SDK | GPL, version 3 or later |
| In the PS5 kit only: Mesa's RADV driver, from PS5_Mesa (mihawk-99) | MIT and others, Mesa's `docs/license.rst` |
| In the PS5 kit only: zlib | zlib |
| Rust crates (`Cargo.lock` of each program) | mostly MIT or Apache 2.0 |

The packages that are made hold these texts in `licenses` or `share/licenses`; `licenses/PS5/SOURCES.txt` of the PS5 kit names the exact
versions and where their source is.

## Not in this repository

The game, its files and its code belong to their owners. The recompiled code that the launcher makes from a player's own copy
stays on that player's PC: do not give it to others. The FGOAC scooby pack belongs to its authors; the launcher gets it from their
own page.
