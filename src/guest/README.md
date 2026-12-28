# What the game's own code runs on

The recompiled game sees the memory of its own program at 0x140000000 and calls Windows functions; this folder answers it.

- `host_image.c`, `host_image_posix.c`: the player's `ago.exe` as memory, never run by the processor.
- `boot/`: the C interfaces between the game's code and the runtime (threads, files, graphics, input).
- `boot/executor/`: `whole_boot.cpp` runs the game from its start to its end; the `guest_*.h` files are the parts of it.
- `boot/module/`: what is compiled with the player's own game into its library (`boot/game_module.h`).

Most parts are in Rust (`src/runtime-rs/src/guest`). The C and C++ files of the same names are what the tests compare those with.
