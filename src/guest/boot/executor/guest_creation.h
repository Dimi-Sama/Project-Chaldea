/* A new Master from the PC's own creation screen, and the way back to the PC's menu (src/runtime-rs/src/guest/creation.rs).
 * All on the game's main thread. */
#ifndef FGO_GUEST_CREATION_H
#define FGO_GUEST_CREATION_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    /* A function of the game, by its address in the image, with COUNT numbers. */
    uint64_t (*call)(void *cpu,uint64_t rva,const uint64_t *args,uint32_t count);
    void (*log)(const char *);
    uint32_t (*pass)(void);
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);     /* of memory that may not be there; 0: read */
    uint32_t (*mode)(uint32_t out[2]);                         /* the game's mode and sub mode; 0: known. OUT is kept otherwise. */
    void (*pointer)(uint32_t kind,uint16_t x,uint16_t y);      /* the player's pointer, FGO_POINTER_* */
    uint32_t (*phase)(void);                                   /* the menu's, FGO_FRONTEND_*; ~0 without a menu */
    void (*ready)(void);                                       /* the game can be shown */
    void (*checked)(uint32_t problem);                         /* fgo_name_problem of the last fgo_creation_check */
    const uint64_t *entry;                                     /* the game's CardEntryMain object, 0 before it was seen */
} fgo_creation_host;
typedef struct fgo_creation fgo_creation;
fgo_creation *fgo_creation_create(const fgo_creation_host *);
void fgo_creation_destroy(fgo_creation *);
/* The next registration takes this name and look (0 male, 1 female); until fgo_creation_stop. */
void fgo_creation_start(fgo_creation *,const char *name,uint32_t look);
void fgo_creation_stop(fgo_creation *);
void fgo_creation_reset(fgo_creation *);
/* The game's own checks of a name, in the next pass: then host.checked. */
void fgo_creation_check(fgo_creation *,const char *name);
/* The game enters a function. 1: it was answered here. */
uint32_t fgo_creation_call(fgo_creation *,void *cpu,uint32_t rva);
/* Whether the game's End Game button is live; and it is pressed from the next pass on. */
uint32_t fgo_creation_can_leave(fgo_creation *);
void fgo_creation_leave(fgo_creation *);
/* Once per pass of the game's main loop. */
void fgo_creation_pass(fgo_creation *,void *cpu);
#ifdef __cplusplus
}
#endif
#endif
