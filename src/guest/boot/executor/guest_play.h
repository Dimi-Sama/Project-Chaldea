/* What a PC answers to the game where the cabinet had a card reader, a title server, a card printer and a card tray: a local
 * player instead (src/runtime-rs/src/guest/play). The game's own functions do everything else; they are called from here. */
#ifndef FGO_GUEST_PLAY_H
#define FGO_GUEST_PLAY_H
#include "arcade_service.h"
#include "local_profile.h"
#include "boot_files.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_play fgo_play;
typedef struct {
    /* a function of the game (its address in the image), up to four arguments; the registers are afterwards what they were */
    uint64_t (*call)(void *cpu,uint64_t rva,const uint64_t *args,uint32_t count);
    /* the same for the one that may raise a C++ exception of the game. 1: it did, and the caller returns at once */
    uint32_t (*call_raising)(void *cpu,uint64_t rva,uint64_t arg);
    void (*log)(const char *text);
    uint32_t (*pass)(void);          /* the game's main loop */
    uint64_t (*now)(void);           /* ns */
    void (*files_lock)(uint32_t take);
    const fgo_arcade_storage *storage; /* the selected Master's; without functions: none */
    fgo_local_reader *reader;          /* or null */
    fgo_boot_files *files;             /* or null */
    const uint32_t *seed;              /* the local profile's number: another one after fgo_play_reset */
} fgo_play_host;
typedef struct {
    const char *events,*event_rows,*event_force,*event_banners; /* FGO_PORTABLE_EVENTS and its three replacements, or null */
    uint8_t title_server;      /* answer what the title server did */
    uint8_t drawn_starter;     /* the first Servant is drawn, not the one that the game shows */
    uint8_t no_sortie_draw,no_quests,original_shutdown,no_deck;
    uint8_t no_growth;         /* QP, materials and Servants are not kept (never kept without the Rust library) */
    uint8_t unused;
} fgo_play_choices;
typedef struct {
    uint64_t calls,starts,cards,cancels,facade_calls,source_queries,source_available;
    uint32_t bound,first_start,first_card,last_slot,local_id,unused; /* the first ones: in which pass */
} fgo_play_reader_counts;
typedef struct {
    fgo_play_reader_counts reader; /* read with the lock of the reader */
    uint32_t free_play,entries,entry_status,entry_pass,deck_bound,deck_reads,deck_cards,deck_issued,deck_owned,deck_refused,shutdown_items,shutdown_sprites;
} fgo_play_counts;
/* The host and what it points to stay until the end. */
fgo_play *fgo_play_create(const fgo_play_host *,const fgo_play_choices *);
void fgo_play_destroy(fgo_play *);
void fgo_play_counts_get(const fgo_play *,fgo_play_counts *);
/* The game is about to enter the function at `rva` (cpu: the thread's cpu_t, the return address on its stack).
 * 1: it was answered, and has returned; 0: the original runs. The first is for any thread, one at a time (the lock of the
 * reader); all others are for the game's main thread. */
uint32_t fgo_play_reader(fgo_play *,void *cpu,uint32_t rva);
uint32_t fgo_play_call(fgo_play *,void *cpu,uint32_t rva);
/* Of every pass. */
void fgo_play_pass(fgo_play *);
/* The state of the game's registration of a new player. */
void fgo_play_registration(fgo_play *,uint32_t state);
/* The game's shutdown begins. */
void fgo_play_shutdown(fgo_play *,void *cpu);
/* The next player is another one. */
void fgo_play_reset(fgo_play *);
#ifdef __cplusplus
}
#endif
#endif
