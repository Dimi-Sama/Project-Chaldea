/* The FSR 4 module (MIT, LICENSE beside it): fsr4up-vk by auz466 (github.com/auz466/fsr4up-vk, commit bef0104), a Vulkan
 * implementation of AMD FSR 4.1.2 for Linux, as a library of its own. fsr4up.cpp is its source with two marked changes.
 *
 * Nothing of AMD's shaders or network data is in this repository or in the library: assets_gen.h only says how big they are
 * and what they bind. They are in a data file that the launcher makes on the player's computer, out of the DLL it downloads
 * from AMD (apps/launcher-rs/src/core/fsr4.rs). After chaldea_fsr4_open() the library answers AMD's FSR API (ffx_api.h). */
#pragma once
#define CHALDEA_FSR4_DATA "fsr-4.1.2.bin"
#define CHALDEA_FSR4_DATA_SIZE 68950288u
#define CHALDEA_FSR4_ENTRY "chaldea_fsr4_open"
/* 1 when the data file is there and has the right size; to be called before the FSR API, once is enough */
typedef int (*chaldea_fsr4_open_fn)(const char *file);
