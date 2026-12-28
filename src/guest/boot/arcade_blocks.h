#ifndef FGO_BOOT_ARCADE_BLOCKS_H
#define FGO_BOOT_ARCADE_BLOCKS_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Guest binding of fgo_arcade_service for the service library linked into the
   reference image (SHA-256 B45623B7...CFFC46). That library keeps two plain
   blocks: one it writes (requests, 0x1870 bytes) and one it reads (state,
   0x1b808 bytes). The original moves them through an encrypted channel to a
   second process; here the same two blocks are exchanged in-process, and the
   channel object is never built.

   Only layouts verified against the library's own code are written. A request
   in a section whose layout is not verified yet is reported through the note
   callback and left unacknowledged, which the library sees as a service that
   has not answered. Sections of protected class are never acknowledged. */
enum { FGO_ARCADE_REQUEST_BLOCK_BYTES=0x1870,FGO_ARCADE_STATE_BLOCK_BYTES=0x1b808 };
typedef struct fgo_arcade_binding fgo_arcade_binding;
typedef void (*fgo_arcade_note_fn)(void *user,const char *text);
typedef struct {
    uint64_t exchanges,requests_served,requests_unserved,requests_protected,unverified_changes;
    uint32_t first_unserved_set,first_unserved_subsystem,first_unserved_task;
    uint64_t first_unserved_exchange;
} fgo_arcade_binding_stats;

fgo_status fgo_arcade_binding_create(fgo_arcade_service *service,fgo_arcade_note_fn note,void *note_user,fgo_arcade_binding **out);
fgo_status fgo_arcade_binding_destroy(fgo_arcade_binding *);
/* One exchange per update of the service library: reads the request block,
   serves what the service serves, and updates the state block in place. */
fgo_status fgo_arcade_binding_exchange(fgo_arcade_binding *,const uint8_t *request_block,uint8_t *state_block);
fgo_status fgo_arcade_binding_stats_get(const fgo_arcade_binding *,fgo_arcade_binding_stats *out);

/* The game's own pre-boot settings file, "ram/PreData.bin" on its application-data drive.
   The game reads it before it starts its cabinet service (file-backed record 0x241e60,
   reader 0x253380, writer 0x256370) and derives the start parameters of that service from
   it: the start-up mode stored here becomes lan_install.server (0x251810 -> 0x246040).
   A missing or damaged file means the game's defaults (0x2524c0): satellite.
   File: {u32 data bytes, u16 CRC of the data, 8 zero bytes, u16 CRC of these 14 bytes},
   then the data; CRC-16 with polynomial 0x1021 and start value 0xffff. Data: u32 0x17111116,
   u32 0x80, settings at +0x40. Only the start-up mode is a choice here; every other byte
   is the game's own default. Encoding it is the set-up an operator does once in the
   game's settings menu; nothing here is an identity or an authorisation. */
enum { FGO_ARCADE_PREDATA_FILE_BYTES=0x90,FGO_ARCADE_STARTUP_SATELLITE=0,FGO_ARCADE_STARTUP_MAIN_UNIT=1 };
typedef struct { uint32_t startup_mode; } fgo_arcade_predata;
fgo_status fgo_arcade_predata_encode(const fgo_arcade_predata *,uint8_t out[FGO_ARCADE_PREDATA_FILE_BYTES]);
/* FGO_INVALID for anything the game's reader would reject. */
fgo_status fgo_arcade_predata_decode(const uint8_t *file,uint64_t bytes,fgo_arcade_predata *out);

#ifdef __cplusplus
}
#endif
#endif
