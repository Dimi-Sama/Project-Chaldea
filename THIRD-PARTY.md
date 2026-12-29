# Licences

Project Chaldea is free software: you can redistribute it and change it under the terms of the GNU General Public License,
version 3 only ([LICENSE](LICENSE)). It comes without any warranty.

## Additional permission under section 7 of the GPL, version 3

If you change this program, or any covered work, by linking or combining it with the NVIDIA DLSS SDK (NGX) or with the unRAR
library, or with changed versions of them, which hold parts covered by their own licences, the licensors of this program give you
the additional permission to convey the resulting work.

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
| AMD FidelityFX FSR 1, FSR 2 and SDK | MIT |
| NVIDIA DLSS SDK | NVIDIA's own licence; not free software |
| LLVM / clang, with which the player's PC compiles the game | Apache 2.0 with LLVM exceptions |
| Microsoft Visual C++ runtime (`msvcp140.dll`, `vcruntime140*.dll`), beside the Windows programs | Microsoft's own terms, as a part of Visual Studio that may be given out |
| unRAR, for rar archives | its own licence: free to use, but not to make a rar compressor |
| Rust crates (`Cargo.lock` of each program) | mostly MIT or Apache 2.0 |

The packages that are made hold these texts in `licenses` or `share/licenses`.

## Not in this repository

The game, its files and its code belong to their owners. The recompiled code that the launcher makes from a player's own copy
stays on that player's PC: do not give it to others. The FGOAC scooby pack belongs to its authors; the launcher gets it from their
own page.
